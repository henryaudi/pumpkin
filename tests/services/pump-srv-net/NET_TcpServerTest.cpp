/**
 ******************************************************************************
 * @file    NET_TcpServerTest.cpp
 * @author  Shangjie Zheng
 * @brief   Tests for the TCP server, over real sockets on 127.0.0.1.
 *          This file tests:
 *           + start()/run() results, and the NET_* front door
 *           + Handlers seeing input in order, including split and pipelined input
 *           + NET_Close() sending queued bytes first
 *           + The read-buffer limit, and queue() refusing what doesn't fit
 *           + Big replies past the write limit (input waits), half-closed clients
 ******************************************************************************
 * @attention
 *
 * Copyright (c) 2026 Shangjie Zheng.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0. See the LICENSE file in the
 * root directory of this repository for the full license text.
 ******************************************************************************
 */

#include "services/pump-srv-net/NET_TcpServer.hpp"

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <string>
#include <thread>

#include "common/log/logger.hpp"
#include "common/stat/status.hpp"

namespace pumpkin::services {
namespace {

constexpr size_t NET_TEST_BIG_REPLY = 60000;  // one big reply line, without its "\n"

/**
 * @brief NET's default config with a chosen port (0 = any free port).
 */
NetServerConfig net_configOnPort(uint16_t u16_Port) {
    NetServerConfig str_Config;
    str_Config.u16_Port = u16_Port;
    return str_Config;
}

/**
 * @brief Opens a TCP connection to 127.0.0.1 on the given port.
 *
 * @return The connected socket, or -1 on failure.
 */
int net_connectTo(uint16_t u16_Port) {
    const int fd_Socket = socket(AF_INET, SOCK_STREAM, 0);
    if (fd_Socket == -1) {
        return -1;
    }
    /* If the server never answers, recv() gives up after 2 seconds instead of hanging the test */
    timeval str_Timeout{};
    str_Timeout.tv_sec = 2;
    setsockopt(fd_Socket, SOL_SOCKET, SO_RCVTIMEO, &str_Timeout, sizeof(str_Timeout));

    sockaddr_in str_Address{};
    str_Address.sin_family = AF_INET;
    str_Address.sin_port   = htons(u16_Port);
    inet_pton(AF_INET, "127.0.0.1", &str_Address.sin_addr);
    if (connect(fd_Socket, reinterpret_cast<sockaddr*>(&str_Address), sizeof(str_Address)) == -1) {
        close(fd_Socket);
        return -1;
    }
    return fd_Socket;
}

/** @brief Sends all of the text, even if the OS accepts it in several pieces. */
void net_sendAll(int fd_Socket, const std::string& sz_Text) {
    size_t siz_Total = 0;
    while (siz_Total < sz_Text.size()) {
        const ssize_t ssiz_Sent =
            send(fd_Socket, sz_Text.data() + siz_Total, sz_Text.size() - siz_Total, 0);
        if (ssiz_Sent <= 0) {
            return;
        }
        siz_Total += static_cast<size_t>(ssiz_Sent);
    }
}

/** @brief Reads until the given number of complete lines arrived (or the 2 s timeout passes). */
std::string net_readLines(int fd_Socket, int int_LineCount) {
    std::string sz_Received;
    int64_t     s64_Lines = 0;
    while (s64_Lines < int_LineCount) {
        std::array<char, 4096> arr_Chunk;
        const ssize_t          ssiz_Read = recv(fd_Socket, arr_Chunk.data(), arr_Chunk.size(), 0);
        if (ssiz_Read <= 0) {
            break;
        }
        const size_t siz_Read = static_cast<size_t>(ssiz_Read);
        s64_Lines += std::count(arr_Chunk.data(), arr_Chunk.data() + siz_Read, '\n');
        sz_Received.append(arr_Chunk.data(), siz_Read);
    }
    return sz_Received;
}

// ---- Test handlers ------------------------------------------------------------------------------

/* Sends every byte straight back */
void net_echoHandler(NetConnId_t u64_ConnId) {
    std::string* ptr_InBuff = nullptr;
    if (NET_Receive(u64_ConnId, &ptr_InBuff) < 0) {
        return;
    }
    NET_Queue(u64_ConnId, *ptr_InBuff);
    ptr_InBuff->clear();
}

/* Sends back one complete line per call; an unfinished line stays for later */
void net_lineEchoHandler(NetConnId_t u64_ConnId) {
    std::string* ptr_InBuff = nullptr;
    if (NET_Receive(u64_ConnId, &ptr_InBuff) < 0) {
        return;
    }
    const size_t siz_End = ptr_InBuff->find('\n');
    if (siz_End == std::string::npos) {
        return;
    }
    NET_Queue(u64_ConnId, ptr_InBuff->substr(0, siz_End + 1));
    ptr_InBuff->erase(0, siz_End + 1);
}

/* Answers each complete line with one big line, to fill the write buffer fast */
void net_bigReplyHandler(NetConnId_t u64_ConnId) {
    std::string* ptr_InBuff = nullptr;
    if (NET_Receive(u64_ConnId, &ptr_InBuff) < 0) {
        return;
    }
    const size_t siz_End = ptr_InBuff->find('\n');
    if (siz_End == std::string::npos) {
        return;
    }
    ptr_InBuff->erase(0, siz_End + 1);
    NET_Queue(u64_ConnId, std::string(NET_TEST_BIG_REPLY, 'v') + "\n");
}

/* Never uses its input, so the read buffer only grows */
void net_ignoreHandler([[maybe_unused]] NetConnId_t u64_ConnId) {}

/* Answers any input with "BYE", then closes */
void net_byeHandler(NetConnId_t u64_ConnId) {
    NET_Queue(u64_ConnId, "BYE\n");
    NET_Close(u64_ConnId);
}

/* Tries to queue 2 MB at once (twice NET_MAX_WRITE_BUFFER), then says whether NET refused it */
void net_hugeSendHandler(NetConnId_t u64_ConnId) {
    std::string* ptr_InBuff = nullptr;
    if (NET_Receive(u64_ConnId, &ptr_InBuff) < 0) {
        return;
    }
    ptr_InBuff->clear();
    const int int_Ret = NET_Queue(u64_ConnId, std::string(2 * 1024 * 1024, 'x'));
    NET_Queue(u64_ConnId, (int_Ret == -P_ERANGE) ? "REFUSED\n" : "QUEUED\n");
}

/* Echoes one line per call. A line "<number> <text>" is held until that number is released; the
   line "bye" also closes the client */
void net_heldEchoHandler(NetConnId_t u64_ConnId) {
    std::string* ptr_InBuff = nullptr;
    if (NET_Receive(u64_ConnId, &ptr_InBuff) < 0) {
        return;
    }
    const size_t siz_End = ptr_InBuff->find('\n');
    if (siz_End == std::string::npos) {
        return;
    }
    const std::string sz_Line = ptr_InBuff->substr(0, siz_End + 1);
    ptr_InBuff->erase(0, siz_End + 1);
    NET_QueueHeld(u64_ConnId, sz_Line, std::strtoull(sz_Line.c_str(), nullptr, 10));
    if (sz_Line == "bye\n") {
        NET_Close(u64_ConnId);
    }
}

/**
 * @brief Tells if nothing arrives for a while.
 *
 * @param fd_Socket The connected socket.
 *
 * @return true if there is nothing to read after 150 ms.
 */
bool net_staysQuiet(int fd_Socket) {
    pollfd str_PollFd{fd_Socket, POLLIN, 0};
    return poll(&str_PollFd, 1, 150) == 0;
}

/* Runs the app's server on a free port in a background thread, with the handler a test picks */
class NetRunningTest : public ::testing::Test {
protected:
    void SetUp() override {
        LOG_Init("info");  // apply our log format before the server logs
    }

    void TearDown() override {
        NET_StopServer();
        if (m_thr_server.joinable()) {
            m_thr_server.join();
        }
        NET_DeinitServer();
    }

    void startWith(NetReceiveHandler_t fn_Handler) {
        ASSERT_EQ(NET_Init(net_configOnPort(0), fn_Handler), P_OK);
        ASSERT_EQ(NET_GetPort(&m_u16_port), P_OK);
        m_thr_server = std::thread([] { NET_RunServer(); });
    }

    int connectClient() {
        return net_connectTo(m_u16_port);
    }

    uint16_t    m_u16_port = 0;
    std::thread m_thr_server;
};

// ---- TcpServer start()/run() --------------------------------------------------------------------

/* start() reports WHY it failed: a port that is already taken gives -P_EADDRINUSE */
TEST(TcpServerStart, PortInUseReturnsAddrInUse) {
    TcpServer obj_First(net_configOnPort(0));
    ASSERT_EQ(obj_First.start(), P_OK);

    TcpServer obj_Second(net_configOnPort(obj_First.port()));
    EXPECT_EQ(obj_Second.start(), -P_EADDRINUSE);
}

/* Issue #9: a failed start() leaves the server not started, so run() reports it */
TEST(TcpServerStart, FailureLeavesServerNotStarted) {
    TcpServer obj_First(net_configOnPort(0));
    ASSERT_EQ(obj_First.start(), P_OK);

    TcpServer obj_Second(net_configOnPort(obj_First.port()));
    EXPECT_EQ(obj_Second.start(), -P_EADDRINUSE);
    EXPECT_EQ(obj_Second.run(net_ignoreHandler), -P_ENOTINIT);
}

/* Issue #9: after a failure, start() can be retried once the port is free */
TEST(TcpServerStart, CanBeRetriedAfterFailure) {
    uint16_t u16_Port = 0;
    {
        TcpServer obj_First(net_configOnPort(0));
        ASSERT_EQ(obj_First.start(), P_OK);
        u16_Port = obj_First.port();

        TcpServer obj_Second(net_configOnPort(u16_Port));
        EXPECT_EQ(obj_Second.start(), -P_EADDRINUSE);
    }  // both destroyed here: the port is free again

    TcpServer obj_Retry(net_configOnPort(u16_Port));
    EXPECT_EQ(obj_Retry.start(), P_OK);
}

/* start() on a server that is already started is refused instead of leaking a second socket */
TEST(TcpServerStart, SecondStartReturnsAlready) {
    TcpServer obj_Server(net_configOnPort(0));
    ASSERT_EQ(obj_Server.start(), P_OK);
    EXPECT_EQ(obj_Server.start(), -P_EALREADY);
}

/* run() without a successful start() returns at once instead of looping forever */
TEST(TcpServerRun, WithoutStartReturnsNotInit) {
    TcpServer obj_Server(net_configOnPort(0));
    EXPECT_EQ(obj_Server.run(net_ignoreHandler), -P_ENOTINIT);
}

TEST(TcpServerRun, NullHandlerIsInvalid) {
    TcpServer obj_Server(net_configOnPort(0));
    ASSERT_EQ(obj_Server.start(), P_OK);
    EXPECT_EQ(obj_Server.run(nullptr), -P_EINVARG);
}

/* run() returns P_OK when it stops because stop() was called */
TEST(TcpServerRun, ReturnsZeroAfterStop) {
    TcpServer obj_Server(net_configOnPort(0));
    ASSERT_EQ(obj_Server.start(), P_OK);

    int         int_RunResult = -P_EIO;
    std::thread thr_Server([&] { int_RunResult = obj_Server.run(net_ignoreHandler); });
    obj_Server.stop();
    thr_Server.join();
    EXPECT_EQ(int_RunResult, P_OK);
}

// ---- Moving bytes -------------------------------------------------------------------------------

TEST_F(NetRunningTest, EchoesBytesBack) {
    startWith(net_echoHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    net_sendAll(fd_Client, "hello\n");
    EXPECT_EQ(net_readLines(fd_Client, 1), "hello\n");
    close(fd_Client);
}

TEST_F(NetRunningTest, ConnectionStaysOpenBetweenSends) {
    startWith(net_echoHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    net_sendAll(fd_Client, "one\n");
    EXPECT_EQ(net_readLines(fd_Client, 1), "one\n");
    net_sendAll(fd_Client, "two\n");
    EXPECT_EQ(net_readLines(fd_Client, 1), "two\n");
    close(fd_Client);
}

TEST_F(NetRunningTest, PipelinedLinesAreHandledInOrder) {
    startWith(net_lineEchoHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    net_sendAll(fd_Client, "a\nb\nc\n");
    EXPECT_EQ(net_readLines(fd_Client, 3), "a\nb\nc\n");
    close(fd_Client);
}

TEST_F(NetRunningTest, LineSplitAcrossSendsIsHandled) {
    startWith(net_lineEchoHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    net_sendAll(fd_Client, "pump");
    net_sendAll(fd_Client, "kin\nnext\n");
    EXPECT_EQ(net_readLines(fd_Client, 2), "pumpkin\nnext\n");
    close(fd_Client);
}

TEST_F(NetRunningTest, CloseSendsQueuedBytesFirst) {
    startWith(net_byeHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    net_sendAll(fd_Client, "hi\n");
    EXPECT_EQ(net_readLines(fd_Client, 1), "BYE\n");

    /* Then the server closes: recv() reports end of stream */
    std::array<char, 16> arr_Buffer;
    EXPECT_EQ(recv(fd_Client, arr_Buffer.data(), arr_Buffer.size(), 0), 0);
    close(fd_Client);
}

// ---- Limits -------------------------------------------------------------------------------------

TEST_F(NetRunningTest, TooMuchUnusedInputClosesTheClient) {
    startWith(net_ignoreHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    /* 2 MB that the handler never uses: more than NET_MAX_READ_BUFFER (1 MB). net_sendAll() stops
       early once NET has closed the connection */
    net_sendAll(fd_Client, std::string(2 * 1024 * 1024, 'A'));

    std::array<char, 16> arr_Buffer;
    EXPECT_LE(recv(fd_Client, arr_Buffer.data(), arr_Buffer.size(), 0), 0);
    close(fd_Client);
}

TEST_F(NetRunningTest, OversizedQueueIsRefused) {
    startWith(net_hugeSendHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    net_sendAll(fd_Client, "go\n");
    EXPECT_EQ(net_readLines(fd_Client, 1), "REFUSED\n");  // no 'x' bytes before it
    close(fd_Client);
}

TEST_F(NetRunningTest, BigRepliesAllArriveDespiteWriteLimit) {
    startWith(net_bigReplyHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    /* 40 big replies are ~2.4 MB, more than NET_MAX_WRITE_BUFFER. Send every line first and only
       then start reading: input must wait for room instead of being refused */
    const int   int_Count = 40;
    std::string sz_Lines;
    std::string sz_Expected;
    for (int int_I = 0; int_I < int_Count; ++int_I) {
        sz_Lines += "go\n";
        sz_Expected += std::string(NET_TEST_BIG_REPLY, 'v') + "\n";
    }
    net_sendAll(fd_Client, sz_Lines);
    EXPECT_EQ(net_readLines(fd_Client, int_Count), sz_Expected);
    close(fd_Client);
}

// ---- Half-close ---------------------------------------------------------------------------------

/* Bug 3: half-close */
TEST_F(NetRunningTest, HalfClosedClientStillGetsAllReplies) {
    startWith(net_lineEchoHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    /* Like `printf ... | nc -N`: send everything, then close only our sending direction */
    net_sendAll(fd_Client, "a\nb\nc\n");
    shutdown(fd_Client, SHUT_WR);
    EXPECT_EQ(net_readLines(fd_Client, 3), "a\nb\nc\n");
    close(fd_Client);
}

/* Bug 3: half-close while replies are held back by the write-buffer limit */
TEST_F(NetRunningTest, HalfClosedClientStillGetsAllBigReplies) {
    startWith(net_bigReplyHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    /* ~2.4 MB of replies are still waiting when the client stops sending */
    const int   int_Count = 40;
    std::string sz_Lines;
    std::string sz_Expected;
    for (int int_I = 0; int_I < int_Count; ++int_I) {
        sz_Lines += "go\n";
        sz_Expected += std::string(NET_TEST_BIG_REPLY, 'v') + "\n";
    }
    net_sendAll(fd_Client, sz_Lines);
    shutdown(fd_Client, SHUT_WR);
    EXPECT_EQ(net_readLines(fd_Client, int_Count), sz_Expected);
    close(fd_Client);
}

/* Bug 3: after the replies, the server closes too (no leaked connection) */
TEST_F(NetRunningTest, HalfClosedClientIsClosedAfterReplies) {
    startWith(net_lineEchoHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    net_sendAll(fd_Client, "a\n");
    shutdown(fd_Client, SHUT_WR);
    EXPECT_EQ(net_readLines(fd_Client, 1), "a\n");

    /* After the last reply, the server closes its side too: recv() reports end of stream */
    std::array<char, 16> arr_Buffer;
    EXPECT_EQ(recv(fd_Client, arr_Buffer.data(), arr_Buffer.size(), 0), 0);
    close(fd_Client);
}

// ---- Held replies -------------------------------------------------------------------------------

TEST_F(NetRunningTest, HeldReplyWaitsForItsRelease) {
    startWith(net_heldEchoHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    net_sendAll(fd_Client, "1 a\n2 b\n");
    EXPECT_TRUE(net_staysQuiet(fd_Client));
    NET_Release(1);
    EXPECT_EQ(net_readLines(fd_Client, 1), "1 a\n");
    EXPECT_TRUE(net_staysQuiet(fd_Client));
    NET_Release(2);
    NET_Release(1);  // lower: ignored
    EXPECT_EQ(net_readLines(fd_Client, 1), "2 b\n");

    /* Already released: goes at once */
    net_sendAll(fd_Client, "2 c\n");
    EXPECT_EQ(net_readLines(fd_Client, 1), "2 c\n");
    close(fd_Client);
}

TEST_F(NetRunningTest, LaterRepliesWaitBehindAHeldOne) {
    startWith(net_heldEchoHandler);
    const int fd_Client = connectClient();
    const int fd_Other  = connectClient();
    ASSERT_NE(fd_Client, -1);
    ASSERT_NE(fd_Other, -1);

    net_sendAll(fd_Client, "x\n5 a\ny\n");
    EXPECT_EQ(net_readLines(fd_Client, 1), "x\n");
    EXPECT_TRUE(net_staysQuiet(fd_Client));

    /* Only this client waits */
    net_sendAll(fd_Other, "z\n");
    EXPECT_EQ(net_readLines(fd_Other, 1), "z\n");

    NET_Release(5);
    EXPECT_EQ(net_readLines(fd_Client, 2), "5 a\ny\n");
    close(fd_Client);
    close(fd_Other);
}

TEST_F(NetRunningTest, ClosingClientsStillGetHeldReplies) {
    startWith(net_heldEchoHandler);
    const int fd_Closed     = connectClient();  // closed by the handler
    const int fd_HalfClosed = connectClient();  // the client closes its sending side
    ASSERT_NE(fd_Closed, -1);
    ASSERT_NE(fd_HalfClosed, -1);

    net_sendAll(fd_Closed, "1 a\nbye\n");
    net_sendAll(fd_HalfClosed, "1 b\n");
    shutdown(fd_HalfClosed, SHUT_WR);

    EXPECT_TRUE(net_staysQuiet(fd_Closed));
    EXPECT_TRUE(net_staysQuiet(fd_HalfClosed));

    /* Asking for one line more than there is reads until the server closes */
    NET_Release(1);
    EXPECT_EQ(net_readLines(fd_Closed, 3), "1 a\nbye\n");
    EXPECT_EQ(net_readLines(fd_HalfClosed, 2), "1 b\n");
    close(fd_Closed);
    close(fd_HalfClosed);
}

TEST_F(NetRunningTest, ReleaseWakesTheServer) {
    startWith(net_heldEchoHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    /* Without the wake-up, each release would wait for the 100 ms poll() timeout */
    std::chrono::steady_clock::duration obj_Waited{};
    for (uint64_t i = 1; i <= 20; i++) {
        const std::string sz_Line = std::to_string(i) + " a\n";
        net_sendAll(fd_Client, sz_Line);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));  // let the server fall asleep
        const auto obj_Start = std::chrono::steady_clock::now();
        NET_Release(i);
        ASSERT_EQ(net_readLines(fd_Client, 1), sz_Line);
        obj_Waited += std::chrono::steady_clock::now() - obj_Start;
    }
    EXPECT_LT(obj_Waited, std::chrono::milliseconds(500));

    /* Then it must sleep again, not keep waking for the same releases */
    const std::clock_t obj_CpuBefore = std::clock();
    EXPECT_TRUE(net_staysQuiet(fd_Client));
    EXPECT_LT(std::clock() - obj_CpuBefore, CLOCKS_PER_SEC / 20);  // 50 ms of the 150 ms
    close(fd_Client);
}

TEST_F(NetRunningTest, HeldRepliesPauseReadingUntilReleased) {
    startWith(net_heldEchoHandler);
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    /* 600 KB of held replies: over the 256 KB at which the server stops handling input */
    const std::string sz_Line = "1 " + std::string(997, 'v') + "\n";
    std::string       sz_All;
    for (int i = 0; i < 600; i++) {
        sz_All += sz_Line;
    }
    std::thread thr_Sender([&] { net_sendAll(fd_Client, sz_All); });
    EXPECT_TRUE(net_staysQuiet(fd_Client));
    NET_Release(1);
    EXPECT_EQ(net_readLines(fd_Client, 600), sz_All);
    thr_Sender.join();
    close(fd_Client);
}

// ---- NET front door -----------------------------------------------------------------------------

/* The front door uses process-wide state: make sure no server is left behind */
class NetFrontDoorTest : public ::testing::Test {
protected:
    void TearDown() override {
        NET_DeinitServer();
    }
};

TEST_F(NetFrontDoorTest, RunBeforeInitIsNotInit) {
    EXPECT_EQ(NET_RunServer(), -P_ENOTINIT);
}

TEST_F(NetFrontDoorTest, StopAndDeinitWithoutServerAreHarmless) {
    NET_StopServer();
    NET_DeinitServer();
    EXPECT_EQ(NET_RunServer(), -P_ENOTINIT);
}

TEST_F(NetFrontDoorTest, CallsBeforeInitAreNotInit) {
    std::string* ptr_InBuff = nullptr;
    uint16_t     u16_Port   = 0;
    EXPECT_EQ(NET_Receive(1, &ptr_InBuff), -P_ENOTINIT);
    EXPECT_EQ(NET_Queue(1, "x"), -P_ENOTINIT);
    EXPECT_EQ(NET_Close(1), -P_ENOTINIT);
    EXPECT_EQ(NET_GetPort(&u16_Port), -P_ENOTINIT);
}

TEST_F(NetFrontDoorTest, InitRunStopDeinit) {
    ASSERT_EQ(NET_Init(net_configOnPort(0), net_ignoreHandler), P_OK);

    std::thread thr_Server([] { EXPECT_EQ(NET_RunServer(), P_OK); });
    NET_StopServer();  // from another thread, as a signal handler would
    thr_Server.join();

    NET_DeinitServer();
    EXPECT_EQ(NET_RunServer(), -P_ENOTINIT);  // the server is gone
}

TEST_F(NetFrontDoorTest, SecondInitIsAlready) {
    ASSERT_EQ(NET_Init(net_configOnPort(0), net_ignoreHandler), P_OK);
    EXPECT_EQ(NET_Init(net_configOnPort(0), net_ignoreHandler), -P_EALREADY);
}

TEST_F(NetFrontDoorTest, FailedInitKeepsNothingAndCanRetry) {
    TcpServer obj_Blocker(net_configOnPort(0));  // takes a port
    ASSERT_EQ(obj_Blocker.start(), P_OK);

    EXPECT_EQ(NET_Init(net_configOnPort(obj_Blocker.port()), net_ignoreHandler), -P_EADDRINUSE);
    EXPECT_EQ(NET_RunServer(), -P_ENOTINIT);  // nothing was kept

    EXPECT_EQ(NET_Init(net_configOnPort(0), net_ignoreHandler), P_OK);  // retry works
}

TEST_F(NetFrontDoorTest, NullHandlerIsInvalid) {
    EXPECT_EQ(NET_Init(net_configOnPort(0), nullptr), -P_EINVARG);
    EXPECT_EQ(NET_RunServer(), -P_ENOTINIT);
}

TEST_F(NetFrontDoorTest, BadBindIpIsInvalid) {
    NetServerConfig str_Config = net_configOnPort(0);
    str_Config.sz_BindIp       = "not-an-ip";
    EXPECT_EQ(NET_Init(str_Config, net_ignoreHandler), -P_EINVARG);
}

TEST_F(NetFrontDoorTest, UnknownConnectionIsInvalid) {
    ASSERT_EQ(NET_Init(net_configOnPort(0), net_ignoreHandler), P_OK);
    std::string* ptr_InBuff = nullptr;
    EXPECT_EQ(NET_Receive(12345, &ptr_InBuff), -P_EINVARG);
    EXPECT_EQ(NET_Queue(12345, "x"), -P_EINVARG);
    EXPECT_EQ(NET_Close(12345), -P_EINVARG);
}

TEST_F(NetFrontDoorTest, NullOutParamsAreInvalid) {
    ASSERT_EQ(NET_Init(net_configOnPort(0), net_ignoreHandler), P_OK);
    EXPECT_EQ(NET_Receive(1, nullptr), -P_EINVARG);
    EXPECT_EQ(NET_GetPort(nullptr), -P_EINVARG);
}

}  // namespace
}  // namespace pumpkin::services
