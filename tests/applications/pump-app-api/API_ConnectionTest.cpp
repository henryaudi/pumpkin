/**
 ******************************************************************************
 * @file    API_ConnectionTest.cpp
 * @author  Shangjie Zheng
 * @brief   End-to-end tests for the client API: ApiConnection against a real server
 *          (NET + PDO + PWP + CDE) on 127.0.0.1.
 *          This file tests:
 *           + connect() / close() / isConnected(), reconnecting
 *           + ping(), set(), get(), del() and their out-parameters
 *           + execute() with a request the server rejects (error reply, connection stays open)
 *           + Requests the client can't encode, and calls before connect()
 *           + A big value split over several reads, and the server going away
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

#include "applications/pump-app-api/API_Connection.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <thread>

#include "applications/pump-app-eng/ENG_KvStore.hpp"
#include "applications/pump-app-pdo/PDO_Orchestrator.hpp"
#include "common/pump-cmn-log/LOG_Logger.hpp"
#include "common/pump-cmn-stat/STAT_Status.hpp"
#include "services/pump-srv-net/NET_TcpServer.hpp"
#include "services/pump-srv-pwp/PWP_Codec.hpp"  // PWP_MAX_LINE_LENGTH

namespace pumpkin::applications {
namespace {

constexpr size_t API_TEST_BIG_VALUE = 60000;  // bigger than one client read (4096 bytes)

/**
 * @brief A client config for 127.0.0.1 on the given port, with the default timeout.
 */
services::NetClientConfig api_clientConfig(uint16_t u16_Port) {
    services::NetClientConfig str_Config;
    str_Config.u16_Port = u16_Port;
    return str_Config;
}

/* Runs the real server (NET + PDO) on a free port in a background thread for each test */
class ApiConnectionTest : public ::testing::Test {
protected:
    void SetUp() override {
        LOG_Init("info");  // apply our log format before the server logs
        ASSERT_EQ(PDO_Init(&m_obj_store), P_OK);

        services::NetServerConfig str_ServerConfig;
        str_ServerConfig.u16_Port = 0;  // any free port
        ASSERT_EQ(services::NET_Init(str_ServerConfig, PDO_OnReceive), P_OK);
        ASSERT_EQ(services::NET_GetPort(&m_u16_port), P_OK);
        m_thr_server = std::thread([] { services::NET_RunServer(); });
    }

    void TearDown() override {
        stopServer();
        PDO_Deinit();  // after NET: no handler call can still be running
    }

    /* Safe to call twice: the second call finds nothing to stop */
    void stopServer() {
        services::NET_StopServer();
        if (m_thr_server.joinable()) {
            m_thr_server.join();
        }
        services::NET_DeinitServer();  // closes every client connection
    }

    KvStore     m_obj_store;
    uint16_t    m_u16_port = 0;
    std::thread m_thr_server;
};

// ---- connect() / close() ------------------------------------------------------------------------

TEST_F(ApiConnectionTest, ConnectAndClose) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    EXPECT_FALSE(obj_Client.isConnected());

    ASSERT_EQ(obj_Client.connect(), P_OK);
    EXPECT_TRUE(obj_Client.isConnected());
    EXPECT_EQ(obj_Client.connect(), -P_EALREADY);

    obj_Client.close();
    EXPECT_FALSE(obj_Client.isConnected());
    obj_Client.close();  // harmless when already closed
}

TEST_F(ApiConnectionTest, ReconnectsAfterClose) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Client.connect(), P_OK);
    ASSERT_EQ(obj_Client.set("name", "pumpkin"), P_OK);
    obj_Client.close();

    /* A new connection to the same server sees the same store */
    ASSERT_EQ(obj_Client.connect(), P_OK);
    std::string sz_Value;
    bool        bol_Found = false;
    ASSERT_EQ(obj_Client.get("name", &sz_Value, &bol_Found), P_OK);
    EXPECT_TRUE(bol_Found);
    EXPECT_EQ(sz_Value, "pumpkin");
}

TEST_F(ApiConnectionTest, CallsBeforeConnectAreNotInit) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    std::string   sz_Value;
    bool          bol_Flag = false;

    EXPECT_EQ(obj_Client.ping(), -P_ENOTINIT);
    EXPECT_EQ(obj_Client.get("name", &sz_Value, &bol_Flag), -P_ENOTINIT);
    EXPECT_EQ(obj_Client.set("name", "pumpkin"), -P_ENOTINIT);
    EXPECT_EQ(obj_Client.del("name", &bol_Flag), -P_ENOTINIT);
}

// ---- Requests -----------------------------------------------------------------------------------

TEST_F(ApiConnectionTest, PingSucceeds) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Client.connect(), P_OK);
    EXPECT_EQ(obj_Client.ping(), P_OK);
}

TEST_F(ApiConnectionTest, SetThenGetReturnsTheValue) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    ASSERT_EQ(obj_Client.set("name", "pumpkin"), P_OK);
    std::string sz_Value;
    bool        bol_Found = false;
    ASSERT_EQ(obj_Client.get("name", &sz_Value, &bol_Found), P_OK);
    EXPECT_TRUE(bol_Found);
    EXPECT_EQ(sz_Value, "pumpkin");

    /* set() replaces the old value */
    ASSERT_EQ(obj_Client.set("name", "squash"), P_OK);
    ASSERT_EQ(obj_Client.get("name", &sz_Value, &bol_Found), P_OK);
    EXPECT_EQ(sz_Value, "squash");
}

TEST_F(ApiConnectionTest, GetMissingKeyIsNotFound) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    std::string sz_Value  = "untouched";
    bool        bol_Found = true;
    ASSERT_EQ(obj_Client.get("missing", &sz_Value, &bol_Found), P_OK);
    EXPECT_FALSE(bol_Found);
    EXPECT_EQ(sz_Value, "untouched");  // left unchanged, as documented
}

TEST_F(ApiConnectionTest, DelReportsWhetherTheKeyExisted) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Client.connect(), P_OK);
    ASSERT_EQ(obj_Client.set("name", "pumpkin"), P_OK);

    bool bol_Deleted = false;
    ASSERT_EQ(obj_Client.del("name", &bol_Deleted), P_OK);
    EXPECT_TRUE(bol_Deleted);

    ASSERT_EQ(obj_Client.del("name", &bol_Deleted), P_OK);
    EXPECT_FALSE(bol_Deleted);

    std::string sz_Value;
    bool        bol_Found = true;
    ASSERT_EQ(obj_Client.get("name", &sz_Value, &bol_Found), P_OK);
    EXPECT_FALSE(bol_Found);
}

TEST_F(ApiConnectionTest, NullOutputsAreInvalid) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    std::string          sz_Value;
    bool                 bol_Flag = false;
    services::PwpRequest str_Request;
    str_Request.enm_Opcode = services::PwpOpcode::OP_PING;

    EXPECT_EQ(obj_Client.get("name", nullptr, &bol_Flag), -P_EINVARG);
    EXPECT_EQ(obj_Client.get("name", &sz_Value, nullptr), -P_EINVARG);
    EXPECT_EQ(obj_Client.del("name", nullptr), -P_EINVARG);
    EXPECT_EQ(obj_Client.execute(str_Request, nullptr), -P_EINVARG);
    EXPECT_TRUE(obj_Client.isConnected());  // nothing was sent
}

TEST_F(ApiConnectionTest, BigValueRoundTrips) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    /* The reply line is much longer than one read: execute() must keep reading */
    const std::string sz_Big(API_TEST_BIG_VALUE, 'v');
    ASSERT_EQ(obj_Client.set("big", sz_Big), P_OK);

    std::string sz_Value;
    bool        bol_Found = false;
    ASSERT_EQ(obj_Client.get("big", &sz_Value, &bol_Found), P_OK);
    EXPECT_TRUE(bol_Found);
    EXPECT_EQ(sz_Value, sz_Big);
}

TEST_F(ApiConnectionTest, TwoConnectionsShareTheStore) {
    ApiConnection obj_Writer(api_clientConfig(m_u16_port));
    ApiConnection obj_Reader(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Writer.connect(), P_OK);
    ASSERT_EQ(obj_Reader.connect(), P_OK);

    ASSERT_EQ(obj_Writer.set("name", "pumpkin"), P_OK);
    std::string sz_Value;
    bool        bol_Found = false;
    ASSERT_EQ(obj_Reader.get("name", &sz_Value, &bol_Found), P_OK);
    EXPECT_TRUE(bol_Found);
    EXPECT_EQ(sz_Value, "pumpkin");
}

// ---- Errors -------------------------------------------------------------------------------------

/* The client refuses before sending: the connection is untouched and still usable */
TEST_F(ApiConnectionTest, ArgumentThatCantBeEncodedIsInvalid) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    EXPECT_EQ(obj_Client.set("my key", "pumpkin"), -P_EINVARG);
    EXPECT_EQ(obj_Client.set("name", ""), -P_EINVARG);
    EXPECT_TRUE(obj_Client.isConnected());
    EXPECT_EQ(obj_Client.ping(), P_OK);
}

TEST_F(ApiConnectionTest, TooLongRequestIsRange) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    const std::string sz_Huge(services::PWP_MAX_LINE_LENGTH, 'v');
    EXPECT_EQ(obj_Client.set("big", sz_Huge), -P_ERANGE);
    EXPECT_TRUE(obj_Client.isConnected());
    EXPECT_EQ(obj_Client.ping(), P_OK);
}

/* The server rejects the request: execute() still succeeds, because a reply arrived */
TEST_F(ApiConnectionTest, ServerErrorIsAReplyAndKeepsTheConnection) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Client.connect(), P_OK);

    services::PwpRequest str_Request;
    str_Request.enm_Opcode = services::PwpOpcode::OP_GET;
    str_Request.vec_Args   = {"a", "b"};  // GET takes exactly one key

    services::PwpReply str_Reply;
    ASSERT_EQ(obj_Client.execute(str_Request, &str_Reply), P_OK);
    EXPECT_EQ(str_Reply.enm_Type, services::PwpReplyType::RPL_ERROR);
    EXPECT_EQ(str_Reply.sz_Payload, "GET takes exactly one argument");
    EXPECT_EQ(str_Reply.u8_Status, static_cast<uint8_t>(P_EIO));  // text carries no status code

    EXPECT_TRUE(obj_Client.isConnected());
    EXPECT_EQ(obj_Client.ping(), P_OK);
}

TEST_F(ApiConnectionTest, ServerGoingAwayClosesTheConnection) {
    ApiConnection obj_Client(api_clientConfig(m_u16_port));
    ASSERT_EQ(obj_Client.connect(), P_OK);
    ASSERT_EQ(obj_Client.ping(), P_OK);

    stopServer();

    EXPECT_LT(obj_Client.ping(), 0);
    EXPECT_FALSE(obj_Client.isConnected());
    EXPECT_EQ(obj_Client.ping(), -P_ENOTINIT);
}

}  // namespace
}  // namespace pumpkin::applications
