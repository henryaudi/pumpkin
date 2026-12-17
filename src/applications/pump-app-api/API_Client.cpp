/**
 ******************************************************************************
 * @file    API_Client.cpp
 * @author  Shangjie Zheng
 * @brief   Pumpkin client API (API): request helpers.
 *          This file provides functions to:
 *           + Build a PING / GET / SET / DEL request and run it with execute()
 *           + Turn the reply into a status code and out-parameters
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

#include "applications/pump-app-api/API_Client.hpp"

#include <string>

#include "common/pump-cmn-log/LOG_Logger.hpp"
#include "common/pump-cmn-stat/STAT_Status.hpp"

LOG_MODULE_REGISTER(API, LOG_LEVEL_DBG)

namespace pumpkin::applications {

namespace {
// ================================================================================================
// PRIVATE SCOPE
// ================================================================================================

/**
 * @brief Picks the error code to return when a reply is not the type the caller expected.
 *
 * @param str_Reply The reply received.
 *
 * @return The server's status (negative) for an error reply; -P_EIO for any other reply type.
 */
int api_statusOf(const services::PwpReply& str_Reply) {
    if (str_Reply.enm_Type == services::PwpReplyType::RPL_ERROR) {
        LOG_WRN("server error: %s", str_Reply.sz_Payload.c_str());
        return (str_Reply.u8_Status != 0) ? -static_cast<int>(str_Reply.u8_Status) : -P_EIO;
    }

    LOG_WRN("unexpected reply type %u", static_cast<unsigned>(str_Reply.enm_Type));
    return -P_EIO;
}
}  // namespace

// ================================================================================================
// GLOBAL SCOPE
// ================================================================================================
int ApiClient::ping() {
    services::PwpRequest str_Request;
    str_Request.enm_Opcode = services::PwpOpcode::OP_PING;
    services::PwpReply str_Reply;
    const int          int_Ret = execute(str_Request, &str_Reply);

    if (int_Ret < 0) {
        return int_Ret;
    }
    if (str_Reply.enm_Type != services::PwpReplyType::RPL_PONG) {
        return api_statusOf(str_Reply);
    }

    return P_OK;
}

int ApiClient::get(const std::string& sz_Key, std::string* ptr_Value, bool* ptr_Found) {
    if (ptr_Value == nullptr || ptr_Found == nullptr) {
        return -P_EINVARG;
    }
    *ptr_Found = false;

    services::PwpRequest str_Request{.enm_Opcode = services::PwpOpcode::OP_GET,
                                     .vec_Args   = {sz_Key}};
    services::PwpReply   str_Reply;
    const int            int_Ret = execute(str_Request, &str_Reply);
    if (int_Ret < 0) {
        return int_Ret;
    }

    if (str_Reply.enm_Type == services::PwpReplyType::RPL_NIL) {
        return P_OK;  // no such key
    }
    if (str_Reply.enm_Type != services::PwpReplyType::RPL_VALUE) {
        return api_statusOf(str_Reply);
    }

    *ptr_Value = str_Reply.sz_Payload;
    *ptr_Found = true;
    return P_OK;
}

int ApiClient::set(const std::string& sz_Key, const std::string& sz_Value) {
    services::PwpRequest str_Request{.enm_Opcode = services::PwpOpcode::OP_SET,
                                     .vec_Args   = {sz_Key, sz_Value}};

    services::PwpReply str_Reply;
    const int          int_Ret = execute(str_Request, &str_Reply);
    if (int_Ret < 0) {
        return int_Ret;
    }
    if (str_Reply.enm_Type != services::PwpReplyType::RPL_OK) {
        return api_statusOf(str_Reply);
    }

    return P_OK;
}

int ApiClient::del(const std::string& sz_Key, bool* ptr_Deleted) {
    if (ptr_Deleted == nullptr) {
        return -P_EINVARG;
    }
    *ptr_Deleted = false;

    services::PwpRequest str_Request{.enm_Opcode = services::PwpOpcode::OP_DEL,
                                     .vec_Args   = {sz_Key}};
    services::PwpReply   str_Reply;
    const int            int_Ret = execute(str_Request, &str_Reply);
    if (int_Ret < 0) {
        return int_Ret;
    }
    if (str_Reply.enm_Type != services::PwpReplyType::RPL_INTEGER) {
        return api_statusOf(str_Reply);
    }

    *ptr_Deleted = (str_Reply.s64_Integer != 0);
    return P_OK;
}

}  // namespace pumpkin::applications
