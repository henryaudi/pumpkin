/**
 ******************************************************************************
 * @file    PDO_Orchestrator.cpp
 * @author  Shangjie Zheng
 * @brief   Pumpkin Data Orchestration (PDO).
 *          This file provides functions to:
 *           + Take one complete line from a client's input (NET)
 *           + Parse it (PWP), run it (CDE), encode the reply (PWP)
 *           + Queue the reply, or close the client (NET)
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

#include <cinttypes>
#include <cstdint>
#include <optional>
#include <string>

#include "common/pump-cmn-log/LOG_Logger.hpp"
#include "common/pump-cmn-stat/STAT_Status.hpp"
#include "services/pump-srv-cde/CDE_Dispatcher.hpp"
#include "services/pump-srv-pwp/PWP_Codec.hpp"

LOG_MODULE_REGISTER(PDO, LOG_LEVEL_DBG)

namespace pumpkin::applications {

namespace {
// ================================================================================================
// PRIVATE SCOPE
// ================================================================================================

KvStore* pdo_ptr_store = nullptr;

/**
 * @brief Queues a reply. If it doesn't fit, closes the client: the request has already run, so it
 *        can't be kept for a retry.
 */
void pdo_sendReply(services::NetConnId_t u64_ConnId, const services::PwpReply& str_Reply) {
    const int int_Ret = services::NET_Queue(u64_ConnId, services::PWP_EncodeReply(str_Reply));
    if (int_Ret < 0) {
        LOG_WRN("client %" PRIu64 ": reply not queued (%s), closing", u64_ConnId,
                STAT_ToString(-int_Ret));
        services::NET_Close(u64_ConnId);
    }
}

/**
 * @brief Parses one line, runs it, and queues the reply (an error reply if it doesn't parse).
 */
void pdo_processLine(services::NetConnId_t u64_ConnId, const std::string& sz_Line) {
    const services::PWP_ParsedRequest str_Parsed = services::PWP_ParseLine(sz_Line);
    services::PwpReply                str_Reply;

    if (str_Parsed.opt_Request.has_value()) {
        str_Reply = services::CDE_ExecuteRequest(str_Parsed.opt_Request.value(), *pdo_ptr_store);
    } else {
        str_Reply.enm_Type   = services::PwpReplyType::RPL_ERROR;
        str_Reply.u8_Status  = static_cast<uint8_t>(P_EINVARG);
        str_Reply.sz_Payload = str_Parsed.sz_Error;
    }

    pdo_sendReply(u64_ConnId, str_Reply);
}

/**
 * @brief Tells the client its line is too long, then closes it once that reply is sent.
 */
void pdo_rejectLongLine(services::NetConnId_t u64_ConnId) {
    LOG_WRN("client %" PRIu64 ": line longer than %zu bytes, closing", u64_ConnId,
            services::PWP_MAX_LINE_LENGTH);

    services::PwpReply str_TooLong;
    str_TooLong.enm_Type   = services::PwpReplyType::RPL_ERROR;
    str_TooLong.u8_Status  = static_cast<uint8_t>(P_ERANGE);
    str_TooLong.sz_Payload = "line too long";
    services::NET_Queue(u64_ConnId, services::PWP_EncodeReply(str_TooLong));
    services::NET_Close(u64_ConnId);  // also drops the rest of its input
}
}  // namespace

// ================================================================================================
// GLOBAL SCOPE
// ================================================================================================
int PDO_Init(KvStore* ptr_Store) {
    if (pdo_ptr_store != nullptr) {
        LOG_WRN("PDO_Init() called while PDO is already initialized");
        return -P_EALREADY;
    }
    if (ptr_Store == nullptr) {
        LOG_ERR("PDO_Init() called with a NULL data store");
        return -P_EINVARG;
    }

    pdo_ptr_store = ptr_Store;
    return P_OK;
}

void PDO_OnReceive(services::NetConnId_t u64_ConnId) {
    std::string* ptr_InBuff = nullptr;
    if (pdo_ptr_store == nullptr) {
        LOG_ERR("client %" PRIu64 ": PDO is not initialized, closing", u64_ConnId);
        services::NET_Close(u64_ConnId);
        return;
    }
    if (services::NET_Receive(u64_ConnId, &ptr_InBuff) < 0) {
        LOG_ERR("client %" PRIu64 ": no input buffer, closing", u64_ConnId);
        services::NET_Close(u64_ConnId);
        return;
    }

    /* Extract a complete line or wait for more bytes */
    const std::optional<std::string> opt_Line = services::PWP_ExtractLine(*ptr_InBuff);
    if (!opt_Line.has_value()) {
        if (ptr_InBuff->size() > services::PWP_MAX_LINE_LENGTH) {
            pdo_rejectLongLine(u64_ConnId);
        }
        return;  // not a full line yet: wait for more bytes
    }

    if (opt_Line->find_first_not_of(services::PWP_WHITESPACE) == std::string::npos) {
        /* Ignore blank or whitespace-only lines */
        return;
    }

    pdo_processLine(u64_ConnId, opt_Line.value());
}

void PDO_Deinit() {
    pdo_ptr_store = nullptr;
}

}  // namespace pumpkin::applications
