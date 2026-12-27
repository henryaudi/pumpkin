/**
 ******************************************************************************
 * @file    PDO_OrchestratorTest.cpp
 * @author  Shangjie Zheng
 * @brief   End-to-end tests: NET + PDO + PWP + CDE over real sockets on 127.0.0.1.
 *          This file tests:
 *           + PING, pipelined requests, requests split across sends
 *           + Several clients sharing one store, errors not closing the connection
 *           + Lines longer than PWP_MAX_LINE_LENGTH closing the connection
 *           + Big replies beyond the write-buffer limit
 *           + Half-closed clients still receiving every reply
 *           + PDO_Init()/PDO_Deinit(), and the handler without a store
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

#include "applications/pump-app-pdo/PDO_Orchestrator.hpp"

#include <arpa/inet.h>
#include <gtest/gtest.h>
#include <netinet/in.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <thread>

#include "common/log/logger.hpp"
#include "common/stat/status.hpp"
#include "services/pump-srv-dms/DMS_Manager.hpp"
#include "services/pump-srv-pwp/PWP_Codec.hpp"

namespace pumpkin::applications {
namespace {

/* The four helpers below are copies of the NET test helpers. The TcpClient branch replaces both */

/**
 * @brief NET's default config with a chosen port (0 = any free port).
 */
services::NetServerConfig pdo_configOnPort(uint16_t u16_Port) {
    services::NetServerConfig str_Config;
    str_Config.u16_Port = u16_Port;
    return str_Config;
}

/**
 * @brief Opens a TCP connection to 127.0.0.1 on the given port.
 *
 * @return The connected socket, or -1 on failure.
 */
int pdo_connectTo(uint16_t u16_Port) {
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
void pdo_sendAll(int fd_Socket, const std::string& sz_Text) {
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
std::string pdo_readLines(int fd_Socket, int int_LineCount) {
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

/* Runs NET + PDO on a free port in a background thread for the duration of each test */
class OrchestratorTest : public ::testing::Test {
protected:
    void SetUp() override {
        LOG_Init("info");  // apply our log format before the server logs
        ASSERT_EQ(PDO_Init(&m_obj_store), P_OK);
        ASSERT_EQ(services::NET_Init(pdo_configOnPort(0), PDO_OnReceive), P_OK);
        ASSERT_EQ(services::NET_GetPort(&m_u16_port), P_OK);
        m_thr_server = std::thread([] { services::NET_RunServer(); });
    }

    void TearDown() override {
        services::NET_StopServer();
        if (m_thr_server.joinable()) {
            m_thr_server.join();
        }
        services::NET_DeinitServer();
        PDO_Deinit();  // after NET: no handler call can still be running
    }

    int connectClient() {
        return pdo_connectTo(m_u16_port);
    }

    KvStore     m_obj_store;
    uint16_t    m_u16_port = 0;
    std::thread m_thr_server;
};

TEST_F(OrchestratorTest, PingReturnsPong) {
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    pdo_sendAll(fd_Client, "PING\n");
    EXPECT_EQ(pdo_readLines(fd_Client, 1), "PONG\n");
    close(fd_Client);
}

TEST_F(OrchestratorTest, ConnectionStaysOpenBetweenRequests) {
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    /* Two separate request/reply round trips on the same connection */
    pdo_sendAll(fd_Client, "SET name pumpkin\n");
    EXPECT_EQ(pdo_readLines(fd_Client, 1), "OK\n");
    pdo_sendAll(fd_Client, "GET name\n");
    EXPECT_EQ(pdo_readLines(fd_Client, 1), "VALUE pumpkin\n");
    close(fd_Client);
}

TEST_F(OrchestratorTest, PipelinedRequestsAreAnsweredInOrder) {
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    pdo_sendAll(fd_Client, "SET name pumpkin\nGET name\nDEL name\nGET name\n");
    EXPECT_EQ(pdo_readLines(fd_Client, 4), "OK\nVALUE pumpkin\nINT 1\nNIL\n");
    close(fd_Client);
}

TEST_F(OrchestratorTest, RequestSplitAcrossSendsIsHandled) {
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    pdo_sendAll(fd_Client, "SET na");
    pdo_sendAll(fd_Client, "me pumpkin\nGET name\n");
    EXPECT_EQ(pdo_readLines(fd_Client, 2), "OK\nVALUE pumpkin\n");
    close(fd_Client);
}

TEST_F(OrchestratorTest, ClientsShareTheSameStore) {
    const int fd_Writer = connectClient();
    const int fd_Reader = connectClient();
    ASSERT_NE(fd_Writer, -1);
    ASSERT_NE(fd_Reader, -1);
    pdo_sendAll(fd_Writer, "SET name pumpkin\n");
    EXPECT_EQ(pdo_readLines(fd_Writer, 1), "OK\n");
    pdo_sendAll(fd_Reader, "GET name\n");
    EXPECT_EQ(pdo_readLines(fd_Reader, 1), "VALUE pumpkin\n");
    close(fd_Writer);
    close(fd_Reader);
}

TEST_F(OrchestratorTest, InvalidRequestKeepsConnectionOpen) {
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    pdo_sendAll(fd_Client, "HELLO\nPING\n");
    EXPECT_EQ(pdo_readLines(fd_Client, 2), "ERR Unknown request: 'HELLO'\nPONG\n");
    close(fd_Client);
}

TEST_F(OrchestratorTest, TooLongLineGetsErrorThenCloses) {
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    /* One "line" longer than the limit, with no newline */
    const std::string sz_Huge(services::PWP_MAX_LINE_LENGTH + 1, 'A');
    pdo_sendAll(fd_Client, sz_Huge);

    EXPECT_EQ(pdo_readLines(fd_Client, 1), "ERR line too long\n");

    std::array<char, 16> arr_Buffer;
    const ssize_t        ssiz_Read = recv(fd_Client, arr_Buffer.data(), arr_Buffer.size(), 0);
    EXPECT_LE(ssiz_Read, 0);
    close(fd_Client);
}

/* Bug 6: blank lines get no reply at all */
TEST_F(OrchestratorTest, BlankLinesGetNoReply) {
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    pdo_sendAll(fd_Client, "\n   \n\t\r\nPING\n");
    EXPECT_EQ(pdo_readLines(fd_Client, 1), "PONG\n");
    close(fd_Client);
}

TEST_F(OrchestratorTest, BigPipelinedRepliesAllArriveDespiteWriteLimit) {
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    /* 40 GETs of a 60 KB value produce ~2.4 MB of replies, more than NET_MAX_WRITE_BUFFER (1 MiB).
       Send every request first and only then start reading */
    const std::string sz_Value(60000, 'v');
    const int         int_GetCount = 40;
    std::string       sz_Requests  = "SET big " + sz_Value + "\n";
    for (int int_I = 0; int_I < int_GetCount; ++int_I) {
        sz_Requests += "GET big\n";
    }
    pdo_sendAll(fd_Client, sz_Requests);

    std::string sz_Expected = "OK\n";
    for (int int_I = 0; int_I < int_GetCount; ++int_I) {
        sz_Expected += "VALUE " + sz_Value + "\n";
    }
    EXPECT_EQ(pdo_readLines(fd_Client, int_GetCount + 1), sz_Expected);
    close(fd_Client);
}

/* Bug 3: half-close */
TEST_F(OrchestratorTest, HalfClosedClientStillGetsAllReplies) {
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    /* Like `printf ... | nc -N`: send everything, then close only our sending direction */
    pdo_sendAll(fd_Client, "PING\nSET a 1\nGET a\n");
    shutdown(fd_Client, SHUT_WR);

    EXPECT_EQ(pdo_readLines(fd_Client, 3), "PONG\nOK\nVALUE 1\n");
    close(fd_Client);
}

/* Bug 3: half-close while replies are held back by the write-buffer limit */
TEST_F(OrchestratorTest, HalfClosedClientStillGetsAllBigReplies) {
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);

    const std::string sz_Value(60000, 'v');
    pdo_sendAll(fd_Client, "SET big " + sz_Value + "\n");
    EXPECT_EQ(pdo_readLines(fd_Client, 1), "OK\n");

    /* ~2.4 MB of replies are still pending when the client stops sending */
    const int   int_GetCount = 40;
    std::string sz_Requests;
    for (int int_I = 0; int_I < int_GetCount; ++int_I) {
        sz_Requests += "GET big\n";
    }
    pdo_sendAll(fd_Client, sz_Requests);
    shutdown(fd_Client, SHUT_WR);

    std::string sz_Expected;
    for (int int_I = 0; int_I < int_GetCount; ++int_I) {
        sz_Expected += "VALUE " + sz_Value + "\n";
    }
    EXPECT_EQ(pdo_readLines(fd_Client, int_GetCount), sz_Expected);
    close(fd_Client);
}

/* Bug 3: after the replies, the server closes too (no leaked connection) */
TEST_F(OrchestratorTest, HalfClosedClientIsClosedAfterReplies) {
    const int fd_Client = connectClient();
    ASSERT_NE(fd_Client, -1);
    pdo_sendAll(fd_Client, "PING\n");
    shutdown(fd_Client, SHUT_WR);

    EXPECT_EQ(pdo_readLines(fd_Client, 1), "PONG\n");

    /* After the last reply, the server closes its side too: recv() reports end of stream */
    std::array<char, 16> arr_Buffer;
    const ssize_t        ssiz_Read = recv(fd_Client, arr_Buffer.data(), arr_Buffer.size(), 0);
    EXPECT_EQ(ssiz_Read, 0);
    close(fd_Client);
}

// ---- PDO front door -----------------------------------------------------------------------------

/* PDO and NET keep process-wide state: make sure nothing is left behind */
class PdoFrontDoorTest : public ::testing::Test {
protected:
    void TearDown() override {
        services::NET_DeinitServer();
        PDO_Deinit();
    }
    KvStore m_obj_store;
};

TEST_F(PdoFrontDoorTest, SecondInitIsAlready) {
    ASSERT_EQ(PDO_Init(&m_obj_store), P_OK);
    EXPECT_EQ(PDO_Init(&m_obj_store), -P_EALREADY);
}

TEST_F(PdoFrontDoorTest, NullStoreIsInvalid) {
    EXPECT_EQ(PDO_Init(nullptr), -P_EINVARG);
}

TEST_F(PdoFrontDoorTest, ReceiveWithoutInitClosesTheClient) {
    /* NET runs with PDO's handler, but PDO_Init() was never called */
    ASSERT_EQ(services::NET_Init(pdo_configOnPort(0), PDO_OnReceive), P_OK);
    uint16_t u16_Port = 0;
    ASSERT_EQ(services::NET_GetPort(&u16_Port), P_OK);
    std::thread thr_Server([] { services::NET_RunServer(); });

    /* No ASSERT from here until the join: an early return would leave the thread running */
    const int fd_Client = pdo_connectTo(u16_Port);
    ssize_t   ssiz_Read = 1;
    if (fd_Client != -1) {
        pdo_sendAll(fd_Client, "PING\n");
        std::array<char, 16> arr_Buffer;
        ssiz_Read = recv(fd_Client, arr_Buffer.data(), arr_Buffer.size(), 0);
        close(fd_Client);
    }

    services::NET_StopServer();
    thr_Server.join();

    EXPECT_NE(fd_Client, -1);
    EXPECT_EQ(ssiz_Read, 0);  // closed with no reply
}

// ---- Persistence --------------------------------------------------------------------------------

/* Runs DMS + NET + PDO on one directory. A test can stop and start them again with an empty store
 */
class PdoPersistenceTest : public ::testing::Test {
protected:
    void SetUp() override {
        LOG_Init("info");
        std::string sz_Template = ::testing::TempDir() + "pump-pdo-XXXXXX";
        ASSERT_NE(mkdtemp(sz_Template.data()), nullptr);
        m_str_config.sz_Dir       = sz_Template;
        m_str_config.enm_SyncMode = services::DMS_SyncMode::SYNC_ALWAYS;
    }

    void TearDown() override {
        stopServer();
        if (!m_str_config.sz_Dir.empty()) {
            std::filesystem::remove_all(m_str_config.sz_Dir);
        }
    }

    /** @brief Starts the modules in the same order as main(). */
    void startServer() {
        m_obj_store = KvStore();
        ASSERT_EQ(PDO_Init(&m_obj_store), P_OK);
        ASSERT_EQ(services::DMS_Init(m_str_config, PDO_OnRecover), P_OK);
        ASSERT_EQ(services::NET_Init(pdo_configOnPort(0), PDO_OnReceive), P_OK);
        ASSERT_EQ(services::NET_GetPort(&m_u16_port), P_OK);
        ASSERT_EQ(services::DMS_Run(PDO_OnSaved), P_OK);
        m_thr_server = std::thread([] { services::NET_RunServer(); });
    }

    /** @brief Stops the modules in the same order as main(). */
    void stopServer() {
        services::NET_StopServer();
        if (m_thr_server.joinable()) {
            m_thr_server.join();
        }
        services::DMS_Deinit();
        services::NET_DeinitServer();
        PDO_Deinit();
    }

    /**
     * @brief Sends requests on a new connection and reads the replies.
     *
     * @param sz_Requests   The request lines.
     * @param int_LineCount Number of reply lines to wait for.
     *
     * @return The replies.
     */
    std::string ask(const std::string& sz_Requests, int int_LineCount) const {
        const int fd_Client = pdo_connectTo(m_u16_port);
        pdo_sendAll(fd_Client, sz_Requests);
        const std::string sz_Replies = pdo_readLines(fd_Client, int_LineCount);
        close(fd_Client);
        return sz_Replies;
    }

    services::DMS_Config m_str_config;
    KvStore              m_obj_store;
    uint16_t             m_u16_port = 0;
    std::thread          m_thr_server;
};

TEST_F(PdoPersistenceTest, ChangesSurviveARestart) {
    startServer();
    EXPECT_EQ(ask("SET a 1 b 2\nSET a 3\nSET c 4\nDEL b\nDEL nope\nGET a\n", 6),
              "OK\nOK\nOK\nINT 1\nINT 0\nVALUE 3\n");
    EXPECT_EQ(services::DMS_GetSavedSequence(), 4U);  // DEL nope changed nothing
    stopServer();

    /* The first request is a read: it must not wait for a save that never comes */
    startServer();
    EXPECT_EQ(ask("GET a\nGET b\nGET c\n", 3), "VALUE 3\nNIL\nVALUE 4\n");
    EXPECT_EQ(m_obj_store.size(), 2U);
    EXPECT_EQ(ask("SET d 5\n", 1), "OK\n");
}

TEST_F(PdoPersistenceTest, ChangeIsSavedBeforeItsReply) {
    startServer();
    for (uint64_t i = 1; i <= 20; i++) {
        ASSERT_EQ(ask("SET k v\n", 1), "OK\n");
        ASSERT_GE(services::DMS_GetSavedSequence(), i);
    }
}

TEST_F(PdoPersistenceTest, FailedSaveStopsTheServerWithoutOk) {
    startServer();
    ASSERT_EQ(ask("SET a 1\n", 1), "OK\n");

    /* A file size limit makes write() fail, like a full disk */
    rlimit str_Before{};
    ASSERT_EQ(getrlimit(RLIMIT_FSIZE, &str_Before), 0);
    rlimit str_Limit          = str_Before;
    str_Limit.rlim_cur        = 8;
    const auto ptr_OldHandler = std::signal(SIGXFSZ, SIG_IGN);
    ASSERT_EQ(setrlimit(RLIMIT_FSIZE, &str_Limit), 0);
    const int fd_Client = pdo_connectTo(m_u16_port);
    pdo_sendAll(fd_Client, "SET a 2\n");
    m_thr_server.join();  // returns by itself
    setrlimit(RLIMIT_FSIZE, &str_Before);
    std::signal(SIGXFSZ, ptr_OldHandler);

    EXPECT_LT(services::DMS_GetStatus(), 0);
    stopServer();
    EXPECT_EQ(pdo_readLines(fd_Client, 1), "");  // closed with no reply
    close(fd_Client);

    startServer();
    EXPECT_EQ(ask("GET a\n", 1), "VALUE 1\n");
}

TEST_F(PdoPersistenceTest, RecoveryRefusesBadChanges) {
    middlewares::WAL_Record str_Record;
    str_Record.enm_Type = middlewares::WAL_RecordType::REC_SET;
    str_Record.vec_Args = {"k", "v"};
    EXPECT_EQ(PDO_OnRecover(str_Record), -P_ENOTINIT);

    ASSERT_EQ(PDO_Init(&m_obj_store), P_OK);
    EXPECT_EQ(PDO_OnRecover(str_Record), P_OK);
    str_Record.vec_Args = {"k"};
    EXPECT_EQ(PDO_OnRecover(str_Record), -P_EINVARG);
    str_Record.enm_Type = static_cast<middlewares::WAL_RecordType>(0x7F);
    EXPECT_EQ(PDO_OnRecover(str_Record), -P_EINVARG);
    EXPECT_EQ(m_obj_store.size(), 1U);
}

}  // namespace
}  // namespace pumpkin::applications
