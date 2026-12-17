/**
 ******************************************************************************
 * @file    NET_TcpClientTest.cpp
 * @author  Shangjie Zheng
 * @brief   Tests for the TCP client, against NET's own server on 127.0.0.1.
 *          This file tests:
 *           + connect(): success, twice, bad address, nobody listening, retry
 *           + send()/read()/receive(): round trips, replies split over several reads
 *           + Calls before connect() and after close()
 *           + A silent server (timeout), a server that closes (bytes kept), a full read buffer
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

#include "services/pump-srv-net/NET_TcpClient.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <thread>

#include "common/pump-cmn-log/LOG_Logger.hpp"
#include "common/pump-cmn-stat/STAT_Status.hpp"
#include "services/pump-srv-net/NET_TcpServer.hpp"

namespace pumpkin::services {
namespace {

constexpr size_t   NET_TEST_BIG_REPLY      = 60000;  // one big reply line, without its "\n"
constexpr uint32_t NET_TEST_SHORT_TIMEOUT  = 200;    // ms, for tests that expect a timeout
constexpr int      NET_TEST_MAX_READ_CALLS = 10000;  // stops a read loop that never ends

/**
 * @brief NET's default server config with a chosen port (0 = any free port).
 */
NetServerConfig net_configOnPort(uint16_t u16_Port) {
    NetServerConfig str_Config;
    str_Config.u16_Port = u16_Port;
    return str_Config;
}

/**
 * @brief A client config for 127.0.0.1 on the given port.
 */
NetClientConfig net_clientConfig(uint16_t u16_Port, uint32_t u32_TimeoutMs) {
    NetClientConfig str_Config;
    str_Config.u16_Port      = u16_Port;
    str_Config.u32_TimeoutMs = u32_TimeoutMs;
    return str_Config;
}

/**
 * @brief Reads until the buffer holds at least one "\n", then takes the first line out.
 *
 * @param ptr_Client The connected client.
 * @param ptr_Line   Receives the line, without its "\n".
 *
 * @return P_OK; the first error from read().
 */
int net_readLine(TcpClient* ptr_Client, std::string* ptr_Line) {
    std::string* ptr_InBuff = nullptr;
    int          int_Ret    = ptr_Client->receive(&ptr_InBuff);
    if (int_Ret < 0) {
        return int_Ret;
    }

    while (ptr_InBuff->find('\n') == std::string::npos) {
        int_Ret = ptr_Client->read();
        if (int_Ret < 0) {
            return int_Ret;
        }
    }

    const size_t siz_End = ptr_InBuff->find('\n');
    *ptr_Line            = ptr_InBuff->substr(0, siz_End);
    ptr_InBuff->erase(0, siz_End + 1);
    return P_OK;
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

/* Answers each complete line with one big line */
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

/* Never answers */
void net_ignoreHandler([[maybe_unused]] NetConnId_t u64_ConnId) {}

/* Answers any input with "BYE", then closes */
void net_byeHandler(NetConnId_t u64_ConnId) {
    NET_Queue(u64_ConnId, "BYE\n");
    NET_Close(u64_ConnId);
}

/* Runs NET's server on a free port in a background thread, with the handler a test picks */
class TcpClientTest : public ::testing::Test {
protected:
    void SetUp() override {
        LOG_Init("info");  // apply our log format before the server logs
    }

    void TearDown() override {
        stopServer();
    }

    void startWith(NetReceiveHandler_t fn_Handler) {
        ASSERT_EQ(NET_Init(net_configOnPort(0), fn_Handler), P_OK);
        ASSERT_EQ(NET_GetPort(&m_u16_port), P_OK);
        m_thr_server = std::thread([] { NET_RunServer(); });
    }

    /* Safe to call twice: the second call finds nothing to stop */
    void stopServer() {
        NET_StopServer();
        if (m_thr_server.joinable()) {
            m_thr_server.join();
        }
        NET_DeinitServer();  // closes the listening socket and every connection
    }

    uint16_t    m_u16_port = 0;
    std::thread m_thr_server;
};

// ---- connect() ----------------------------------------------------------------------------------

TEST_F(TcpClientTest, ConnectsToARunningServer) {
    startWith(net_lineEchoHandler);
    TcpClient obj_Client(net_clientConfig(m_u16_port, NET_CLIENT_TIMEOUT_MS));

    EXPECT_FALSE(obj_Client.isConnected());
    ASSERT_EQ(obj_Client.connect(), P_OK);
    EXPECT_TRUE(obj_Client.isConnected());
}

TEST_F(TcpClientTest, SecondConnectIsAlready) {
    startWith(net_lineEchoHandler);
    TcpClient obj_Client(net_clientConfig(m_u16_port, NET_CLIENT_TIMEOUT_MS));

    ASSERT_EQ(obj_Client.connect(), P_OK);
    EXPECT_EQ(obj_Client.connect(), -P_EALREADY);
    EXPECT_TRUE(obj_Client.isConnected());
}

TEST_F(TcpClientTest, BadAddressIsInvalid) {
    NetClientConfig str_Config = net_clientConfig(NET_DEFAULT_PORT, NET_CLIENT_TIMEOUT_MS);
    str_Config.sz_ServerIp     = "not-an-ip";
    TcpClient obj_Client(str_Config);

    EXPECT_EQ(obj_Client.connect(), -P_EINVARG);
    EXPECT_FALSE(obj_Client.isConnected());
}

TEST_F(TcpClientTest, NobodyListeningFailsAndCanBeRetried) {
    /* Find a free port, then close the server so nothing listens on it */
    startWith(net_lineEchoHandler);
    const uint16_t u16_Port = m_u16_port;
    stopServer();

    TcpClient obj_Client(net_clientConfig(u16_Port, NET_CLIENT_TIMEOUT_MS));
    EXPECT_LT(obj_Client.connect(), 0);
    EXPECT_FALSE(obj_Client.isConnected());

    /* Nothing was left open: once a server listens, the same client connects */
    ASSERT_EQ(NET_Init(net_configOnPort(u16_Port), net_lineEchoHandler), P_OK);
    m_thr_server = std::thread([] { NET_RunServer(); });
    EXPECT_EQ(obj_Client.connect(), P_OK);
}

// ---- Not connected ------------------------------------------------------------------------------

TEST_F(TcpClientTest, CallsBeforeConnectAreNotInit) {
    TcpClient    obj_Client(net_clientConfig(NET_DEFAULT_PORT, NET_CLIENT_TIMEOUT_MS));
    std::string* ptr_InBuff = nullptr;

    EXPECT_EQ(obj_Client.send("PING\n"), -P_ENOTINIT);
    EXPECT_EQ(obj_Client.read(), -P_ENOTINIT);
    EXPECT_EQ(obj_Client.receive(&ptr_InBuff), P_OK);  // the (empty) buffer is always there
    EXPECT_TRUE(ptr_InBuff->empty());
    obj_Client.close();  // harmless when not connected
}

TEST_F(TcpClientTest, ReceiveWithNullPointerIsInvalid) {
    TcpClient obj_Client(net_clientConfig(NET_DEFAULT_PORT, NET_CLIENT_TIMEOUT_MS));
    EXPECT_EQ(obj_Client.receive(nullptr), -P_EINVARG);
}

// ---- send() / read() / receive() ----------------------------------------------------------------

TEST_F(TcpClientTest, SendAndReadRoundTrip) {
    startWith(net_lineEchoHandler);
    TcpClient obj_Client(net_clientConfig(m_u16_port, NET_CLIENT_TIMEOUT_MS));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    ASSERT_EQ(obj_Client.send("hello\n"), P_OK);
    std::string sz_Line;
    ASSERT_EQ(net_readLine(&obj_Client, &sz_Line), P_OK);
    EXPECT_EQ(sz_Line, "hello");

    /* The connection stays open for the next round trip */
    ASSERT_EQ(obj_Client.send("again\n"), P_OK);
    ASSERT_EQ(net_readLine(&obj_Client, &sz_Line), P_OK);
    EXPECT_EQ(sz_Line, "again");
}

TEST_F(TcpClientTest, BigReplyArrivesOverSeveralReads) {
    startWith(net_bigReplyHandler);
    TcpClient obj_Client(net_clientConfig(m_u16_port, NET_CLIENT_TIMEOUT_MS));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    /* 60000 bytes can't arrive in one read(): net_readLine() must keep reading */
    ASSERT_EQ(obj_Client.send("give\n"), P_OK);
    std::string sz_Line;
    ASSERT_EQ(net_readLine(&obj_Client, &sz_Line), P_OK);
    EXPECT_EQ(sz_Line, std::string(NET_TEST_BIG_REPLY, 'v'));
}

TEST_F(TcpClientTest, SilentServerTimesOut) {
    startWith(net_ignoreHandler);
    TcpClient obj_Client(net_clientConfig(m_u16_port, NET_TEST_SHORT_TIMEOUT));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    ASSERT_EQ(obj_Client.send("hello\n"), P_OK);
    EXPECT_EQ(obj_Client.read(), -P_ETIMEDOUT);
    EXPECT_TRUE(obj_Client.isConnected());  // a timeout alone doesn't close the client
}

TEST_F(TcpClientTest, ServerCloseKeepsReceivedBytes) {
    startWith(net_byeHandler);
    TcpClient obj_Client(net_clientConfig(m_u16_port, NET_CLIENT_TIMEOUT_MS));
    ASSERT_EQ(obj_Client.connect(), P_OK);
    ASSERT_EQ(obj_Client.send("hi\n"), P_OK);

    /* Read until the server's close is seen */
    int int_Ret = P_OK;
    for (int int_I = 0; int_I < NET_TEST_MAX_READ_CALLS && int_Ret == P_OK; ++int_I) {
        int_Ret = obj_Client.read();
    }
    EXPECT_EQ(int_Ret, -P_ECLOSED);
    EXPECT_FALSE(obj_Client.isConnected());

    /* The reply is still there, and reading again says not connected */
    std::string* ptr_InBuff = nullptr;
    ASSERT_EQ(obj_Client.receive(&ptr_InBuff), P_OK);
    EXPECT_EQ(*ptr_InBuff, "BYE\n");
    EXPECT_EQ(obj_Client.read(), -P_ENOTINIT);

    /* close() drops what was left */
    obj_Client.close();
    EXPECT_TRUE(ptr_InBuff->empty());
}

TEST_F(TcpClientTest, FullReadBufferIsRange) {
    startWith(net_bigReplyHandler);
    TcpClient obj_Client(net_clientConfig(m_u16_port, NET_CLIENT_TIMEOUT_MS));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    /* 20 replies of 60000 bytes are more than NET_CLIENT_MAX_READ_BUFFER (1 MB) */
    std::string sz_Requests;
    for (int int_I = 0; int_I < 20; ++int_I) {
        sz_Requests += "give\n";
    }
    ASSERT_EQ(obj_Client.send(sz_Requests), P_OK);

    /* Read without using anything until the buffer is full */
    int int_Ret = P_OK;
    for (int int_I = 0; int_I < NET_TEST_MAX_READ_CALLS && int_Ret == P_OK; ++int_I) {
        int_Ret = obj_Client.read();
    }
    EXPECT_EQ(int_Ret, -P_ERANGE);
    EXPECT_TRUE(obj_Client.isConnected());

    std::string* ptr_InBuff = nullptr;
    ASSERT_EQ(obj_Client.receive(&ptr_InBuff), P_OK);
    EXPECT_EQ(ptr_InBuff->size(), NET_CLIENT_MAX_READ_BUFFER);

    /* Once some bytes are used, reading works again */
    ptr_InBuff->clear();
    EXPECT_EQ(obj_Client.read(), P_OK);
}

TEST_F(TcpClientTest, ReconnectsAfterClose) {
    startWith(net_lineEchoHandler);
    TcpClient obj_Client(net_clientConfig(m_u16_port, NET_CLIENT_TIMEOUT_MS));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    obj_Client.close();
    EXPECT_FALSE(obj_Client.isConnected());

    ASSERT_EQ(obj_Client.connect(), P_OK);
    ASSERT_EQ(obj_Client.send("back\n"), P_OK);
    std::string sz_Line;
    ASSERT_EQ(net_readLine(&obj_Client, &sz_Line), P_OK);
    EXPECT_EQ(sz_Line, "back");
}

}  // namespace
}  // namespace pumpkin::services
