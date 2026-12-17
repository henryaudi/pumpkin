/**
 ******************************************************************************
 * @file    API_Connection.cpp
 * @author  Shangjie Zheng
 * @brief   Pumpkin client API (API): connection to one server.
 *          This file provides functions to:
 *           + Create and own the TCP transport to one server (NET)
 *           + Encode a request as a text line (PWP) and send it (NET)
 *           + Read until one full reply line arrived (NET) and parse it (PWP)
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

#include <optional>
#include <string>

#include "common/pump-cmn-stat/STAT_Status.hpp"
#include "services/pump-srv-pwp/PWP_Codec.hpp"

namespace pumpkin::applications {

ApiConnection::ApiConnection(const services::NetClientConfig& str_Config)
    : m_ptr_transport(new services::TcpClient(str_Config)) {}

ApiConnection::~ApiConnection() {
    delete m_ptr_transport;
}

int ApiConnection::connect() {
    return m_ptr_transport->connect();
}

void ApiConnection::close() {
    m_ptr_transport->close();
}

bool ApiConnection::isConnected() const {
    return m_ptr_transport->isConnected();
}

int ApiConnection::execute(const services::PwpRequest& str_Request, services::PwpReply* ptr_Reply) {
    if (ptr_Reply == nullptr) {
        return -P_EINVARG;
    }

    /* Encode */
    std::string sz_Line;
    int         int_Ret = services::PWP_EncodeRequest(str_Request, &sz_Line);
    if (int_Ret < 0) {
        return int_Ret;
    }

    int_Ret = m_ptr_transport->send(sz_Line);
    if (int_Ret < 0) {
        m_ptr_transport->close();
        return int_Ret;
    }

    std::string* ptr_InBuff = nullptr;
    int_Ret                 = m_ptr_transport->receive(&ptr_InBuff);
    if (int_Ret < 0) {
        return int_Ret;
    }

    /* Take one full line, or read more bytes until there is one */
    while (true) {
        const std::optional<std::string> opt_Line = services::PWP_ExtractLine(*ptr_InBuff);
        if (opt_Line.has_value()) {
            int_Ret = services::PWP_ParseReplyLine(opt_Line.value(), ptr_Reply);
            if (int_Ret < 0) {
                m_ptr_transport->close();
            }
            return int_Ret;
        }

        int_Ret = m_ptr_transport->read();
        if (int_Ret < 0) {
            m_ptr_transport->close();
            return int_Ret;
        }
    }
}

}  // namespace pumpkin::applications
