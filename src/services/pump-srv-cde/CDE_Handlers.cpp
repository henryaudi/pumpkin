/**
 ******************************************************************************
 * @file    CDE_Handlers.cpp
 * @author  Shangjie Zheng
 * @brief   Command Dispatch Engine (CDE): request handlers.
 *          This file provides functions to:
 *           + Check and run PING, GET, SET and DEL
 *           + Find the handler for an opcode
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

#include "services/pump-srv-cde/CDE_Handlers.hpp"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/pump-cmn-log/LOG_Logger.hpp"
#include "common/pump-cmn-stat/STAT_Status.hpp"

LOG_MODULE_REGISTER(CDE, LOG_LEVEL_DBG)

namespace pumpkin::services {

namespace {
// ================================================================================================
// PRIVATE SCOPE
// ================================================================================================
/* Longest part of a value shown in the log; longer values end with "..." */
constexpr size_t CDE_LOG_VALUE_PREVIEW = 32;

/**
 * @brief Rejects a key that is not valid
 *
 * @param sz_Key    The key to check.
 * @param ptr_Error Receives the error message when the key is invalid.
 *
 * @return P_OK, or -P_ERANGE.
 */
int cde_isKeyValid(const std::string& sz_Key, std::string* ptr_Error) {
    if (sz_Key.size() > PWP_MAX_KEY_SIZE) {
        *ptr_Error = "key too long";
        return -P_ERANGE;
    }

    return P_OK;
}

/**
 * @brief Logs a key and the start of its value at debug level.
 *
 * @param sz_Name  The request name, e.g. "GET".
 * @param sz_Key   The key.
 * @param sz_Value The value; only the first CDE_LOG_VALUE_PREVIEW bytes are shown.
 */
void cde_logValue(const char* sz_Name, const std::string& sz_Key, const std::string& sz_Value) {
    const size_t siz_Shown = std::min(sz_Value.size(), CDE_LOG_VALUE_PREVIEW);
    LOG_DBG("%s '%s' = '%.*s'%s", sz_Name, sz_Key.c_str(), static_cast<int>(siz_Shown),
            sz_Value.c_str(), (sz_Value.size() > siz_Shown) ? "..." : "");
}

/**
 * @brief Handles the PING request.
 *
 * @param str_Request The incoming PING request.
 * @param ptr_Reply   The reply to populate.
 * @param ptr_Error   Receives the error message if the request is invalid.
 *
 * @return P_OK if successful, or -P_ERANGE if the request has arguments.
 */
int cde_handlePing(const PwpRequest& str_Request, applications::KvStore&, PwpReply* ptr_Reply,
                   std::string* ptr_Error) {
    if (!str_Request.vec_Args.empty()) {
        *ptr_Error = "PING does not take any arguments";
        return -P_ERANGE;
    }

    LOG_INF("PING");
    ptr_Reply->enm_Type = PwpReplyType::RPL_PONG;
    return P_OK;
}

int cde_handleGet(const PwpRequest& str_Request, applications::KvStore& obj_Store,
                  PwpReply* ptr_Reply, std::string* ptr_Error) {
    if (str_Request.vec_Args.size() != 1) {
        *ptr_Error = "GET requires exactly one argument";
        return -P_EINVARG;
    }

    const std::string& sz_Key  = str_Request.vec_Args[0];
    const int          int_Ret = cde_isKeyValid(sz_Key, ptr_Error);
    if (int_Ret < 0) {
        return int_Ret;
    }

    std::optional<std::string> opt_Value = obj_Store.get(sz_Key);
    if (!opt_Value.has_value()) {
        LOG_INF("GET '%s': not found", sz_Key.c_str());
        ptr_Reply->enm_Type = PwpReplyType::RPL_NIL;
        return P_OK;
    }

    LOG_INF("GET '%s': found (%zu bytes)", sz_Key.c_str(), opt_Value->size());
    cde_logValue("GET", sz_Key, opt_Value.value());

    ptr_Reply->enm_Type   = PwpReplyType::RPL_VALUE;
    ptr_Reply->sz_Payload = std::move(opt_Value.value());

    return P_OK;
}

int cde_handleSet(const PwpRequest& str_Request, applications::KvStore& obj_Store,
                  PwpReply* ptr_Reply, std::string* ptr_Error) {
    const std::vector<std::string>& vec_Args = str_Request.vec_Args;
    if (vec_Args.empty() || vec_Args.size() % 2 != 0) {
        *ptr_Error = "SET takes key value pairs";
        return -P_EINVARG;
    }

    /* Check all keys are valid */
    for (size_t i = 0; i < vec_Args.size(); i += 2) {
        const int int_Ret = cde_isKeyValid(vec_Args[i], ptr_Error);
        if (int_Ret < 0) {
            return int_Ret;
        }
    }

    /* Set all key-value pairs */
    for (size_t i = 0; i < vec_Args.size(); i += 2) {
        const std::string& sz_Key = vec_Args[i];
        const std::string& sz_Val = vec_Args[i + 1];
        obj_Store.set(sz_Key, sz_Val);

        LOG_INF("SET '%s' (%zu bytes)", sz_Key.c_str(), sz_Val.size());
        cde_logValue("SET", sz_Key, sz_Val);
    }

    ptr_Reply->enm_Type = PwpReplyType::RPL_OK;
    return P_OK;
}

int cde_handleDel(const PwpRequest& str_Request, applications::KvStore& obj_Store,
                  PwpReply* ptr_Reply, std::string* ptr_Error) {
    if (str_Request.vec_Args.size() != 1) {
        *ptr_Error = "DEL takes exactly one argument";
        return -P_EINVARG;
    }

    const std::string& sz_Key  = str_Request.vec_Args[0];
    const int          int_Ret = cde_isKeyValid(sz_Key, ptr_Error);
    if (int_Ret < 0) {
        return int_Ret;
    }

    const bool bol_Deleted = obj_Store.remove(sz_Key);
    LOG_INF("DEL '%s': %s", sz_Key.c_str(), bol_Deleted ? "removed" : "not found");

    ptr_Reply->enm_Type    = PwpReplyType::RPL_INTEGER;
    ptr_Reply->s64_Integer = bol_Deleted ? 1 : 0;
    return P_OK;
}

/* Indexed by opcode value: row N holds opcode N. Add a row here for every new request. */
constexpr CDE_HandlerEntry CDE_HANDLER_TABLE[] = {{PwpOpcode::OP_INVALID, "INVALID", nullptr},
                                                  {PwpOpcode::OP_PING, "PING", cde_handlePing},
                                                  {PwpOpcode::OP_GET, "GET", cde_handleGet},
                                                  {PwpOpcode::OP_SET, "SET", cde_handleSet},
                                                  {PwpOpcode::OP_DEL, "DEL", cde_handleDel}};

constexpr size_t CDE_HANDLER_COUNT = sizeof(CDE_HANDLER_TABLE) / sizeof(CDE_HANDLER_TABLE[0]);

/**
 * @brief True if every row sits at the index of its own opcode (checked at compile time).
 */
constexpr bool cde_isTableInOrder() {
    for (size_t i = 0; i < CDE_HANDLER_COUNT; i++) {
        if (static_cast<size_t>(CDE_HANDLER_TABLE[i].enm_Opcode) != i) {
            return false;
        }
    }

    return true;
}

static_assert(cde_isTableInOrder(), "CDE_HANDLER_TABLE rows must be in opcode order");
}  // namespace

// ================================================================================================
// GLOBAL SCOPE
// ================================================================================================
const CDE_HandlerEntry* CDE_FindHandler(PwpOpcode enm_Opcode) {
    const size_t siz_Idx = static_cast<size_t>(enm_Opcode);
    if (siz_Idx >= CDE_HANDLER_COUNT || CDE_HANDLER_TABLE[siz_Idx].ptr_Handler == nullptr) {
        return nullptr;
    }

    return &CDE_HANDLER_TABLE[siz_Idx];
}

}  // namespace pumpkin::services
