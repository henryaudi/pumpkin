/**
 ******************************************************************************
 * @file    API_Connection.hpp
 * @author  Shangjie Zheng
 * @brief   Pumpkin client API (API): connection to one server.
 *          This file declares:
 *           + ApiConnection: an ApiClient that talks to one Pumpkin server
 *             over its own TCP connection, using the text protocol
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

#ifndef PUMPKIN_API_CONNECTION_HPP_
#define PUMPKIN_API_CONNECTION_HPP_

#include "applications/pump-app-api/API_Client.hpp"
#include "services/pump-srv-net/NET_TcpClient.hpp"
#include "services/pump-srv-net/NET_Transport.hpp"
#include "services/pump-srv-pwp/PWP_Message.hpp"

namespace pumpkin::applications {

class ApiConnection : public ApiClient {
public:
    /**
     * @brief Creates a connection to one server. Nothing is opened until connect() is called.
     *
     * @param str_Config The server to connect to, and how long each wait may take.
     */
    explicit ApiConnection(const services::NetClientConfig& str_Config);

    /**
     * @brief Closes the connection, if open, and frees the transport.
     */
    ~ApiConnection() override;

    ApiConnection(const ApiConnection&)            = delete;
    ApiConnection& operator=(const ApiConnection&) = delete;

    /**
     * @brief Connects to the server.
     *
     * @return P_OK; -P_EALREADY if already connected; -P_ETIMEDOUT if the server didn't answer
     *         in time; another negative P_E* code if connecting failed.
     */
    int connect();

    /**
     * @brief Closes the connection. Harmless if not connected. connect() can be called again.
     */
    void close();

    /**
     * @brief Tells whether the connection is open.
     *
     * @return true after a successful connect(), until close() or a failed execute().
     */
    bool isConnected() const;

    /**
     * @brief Sends one request and waits for its reply (see ApiClient::execute()). Use one
     *        ApiConnection from one thread only.
     *
     * @param str_Request The request to run.
     * @param ptr_Reply   Receives the server's reply. An RPL_ERROR reply is still P_OK here: the
     *                    request got an answer.
     *
     * @return P_OK if a reply was received; -P_EINVARG for a NULL pointer or a request that can't
     *         be encoded; -P_ENOTINIT if not connected; -P_ETIMEDOUT, -P_ECLOSED or another
     *         negative P_E* code if the connection failed (it is closed then).
     */
    int execute(const services::PwpRequest& str_Request, services::PwpReply* ptr_Reply) override;

private:
    services::NetTransport* m_ptr_transport;
};

}  // namespace pumpkin::applications

#endif  // PUMPKIN_API_CONNECTION_HPP_
