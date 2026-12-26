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
#include <vector>

#include "common/log/logger.hpp"
#include "common/stat/status.hpp"
#include "services/pump-srv-cde/CDE_Dispatcher.hpp"
#include "services/pump-srv-dms/DMS_Manager.hpp"
#include "services/pump-srv-pwp/PWP_Codec.hpp"

LOG_MODULE_REGISTER(PDO, LOG_LEVEL_DBG)

namespace pumpkin::applications {

namespace {
// ================================================================================================
// PRIVATE SCOPE
// ================================================================================================

KvStore* pdo_ptr_store   = nullptr;
uint64_t pdo_u64_lastSeq = 0;

/**
 * @brief Queues a reply, held until every change made so far is saved. If it doesn't fit, closes
 *        the client: the request has already run, so it can't be kept for a retry.
 *
 * @param u64_ConnId The connection to answer.
 * @param str_Reply  The reply.
 */
void pdo_sendReply(services::NetConnId_t u64_ConnId, const services::PwpReply& str_Reply) {
    const int int_Ret =
        services::NET_QueueHeld(u64_ConnId, services::PWP_EncodeReply(str_Reply), pdo_u64_lastSeq);
    if (int_Ret < 0) {
        LOG_WRN("client %" PRIu64 ": reply not queued (%s), closing", u64_ConnId,
                STAT_ToString(-int_Ret));
        services::NET_Close(u64_ConnId);
    }
}

/**
 * @brief Queues a change for the disk, if the request made one.
 *
 * @param str_Request The request that ran.
 * @param str_Reply   Its reply.
 *
 * @return P_OK, also if nothing changed; a negative P_E* code if the change can't be saved.
 */
int pdo_saveChange(const services::PwpRequest& str_Request, const services::PwpReply& str_Reply) {
    middlewares::WAL_RecordType enm_RecordType;

    switch (str_Request.enm_Opcode) {
        case services::PwpOpcode::OP_SET:
            if (str_Reply.enm_Type != services::PwpReplyType::RPL_OK) {
                return P_OK;  // SET failed, nothing changed
            }
            enm_RecordType = middlewares::WAL_RecordType::REC_SET;
            break;
        case services::PwpOpcode::OP_DEL:
            if (str_Reply.enm_Type != services::PwpReplyType::RPL_INTEGER ||
                str_Reply.s64_Integer <= 0) {
                return P_OK;  // DEL failed or nothing deleted
            }
            enm_RecordType = middlewares::WAL_RecordType::REC_DEL;
            break;

        default:
            return P_OK;  // GET, PING...: these change nothing on disk
    }

    uint64_t  u64_ChangeSeq = 0;
    const int int_Ret = services::DMS_Append(enm_RecordType, str_Request.vec_Args, &u64_ChangeSeq);
    if (int_Ret == P_OK) {
        pdo_u64_lastSeq = u64_ChangeSeq;
    }

    return int_Ret;
}

/**
 * @brief Runs one request and saves the change it made.
 *
 * @param str_Request The request.
 * @param ptr_Reply   Receives the reply.
 *
 * @return P_OK; a negative P_E* code if the store changed but the change can't be saved.
 */
int pdo_runRequest(const services::PwpRequest& str_Request, services::PwpReply* ptr_Reply) {
    if (str_Request.enm_Opcode == services::PwpOpcode::OP_SET ||
        str_Request.enm_Opcode == services::PwpOpcode::OP_DEL) {
        const int int_Ret = services::DMS_CheckReady();
        if (int_Ret < 0) {
            LOG_WRN("change refused: %s", STAT_ToString(-int_Ret));
            ptr_Reply->enm_Type      = services::PwpReplyType::RPL_ERROR;
            ptr_Reply->u8_Status     = static_cast<uint8_t>(-int_Ret);
            ptr_Reply->u32_RequestId = str_Request.u32_RequestId;
            ptr_Reply->sz_Payload    = "can't save changes right now";

            return P_OK;
        }
    }

    *ptr_Reply = services::CDE_ExecuteRequest(str_Request, *pdo_ptr_store);
    return pdo_saveChange(str_Request, *ptr_Reply);
}

/**
 * @brief Parses one line, runs it, and queues the reply (an error reply if it doesn't parse).
 *
 * @param u64_ConnId The connection the line came from.
 * @param sz_Line    The line, without its line ending.
 */
void pdo_processLine(services::NetConnId_t u64_ConnId, const std::string& sz_Line) {
    const services::PWP_ParsedRequest str_Parsed = services::PWP_ParseLine(sz_Line);
    services::PwpReply                str_Reply;

    if (str_Parsed.opt_Request.has_value()) {
        const int int_Ret = pdo_runRequest(str_Parsed.opt_Request.value(), &str_Reply);
        if (int_Ret < 0) {
            /* Memory is now ahead of the disk: stop, and never say OK */
            LOG_CRT("client %" PRIu64 ": change not saved (%s), stopping", u64_ConnId,
                    STAT_ToString(-int_Ret));

            // TODO: pass to error handling
            services::NET_Close(u64_ConnId);
            services::NET_StopServer();
            return;
        }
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

    pdo_ptr_store   = ptr_Store;
    pdo_u64_lastSeq = 0;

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

int PDO_OnRecover(const middlewares::WAL_Record& str_Record) {
    if (pdo_ptr_store == nullptr) {
        LOG_ERR("PDO_OnRecover() called before PDO_Init()");
        return -P_ENOTINIT;
    }

    const std::vector<std::string>& vec_Args = str_Record.vec_Args;

    if (str_Record.enm_Type == middlewares::WAL_RecordType::REC_SET && !vec_Args.empty() &&
        vec_Args.size() % 2 == 0) {
        for (size_t i = 0; i < vec_Args.size(); i += 2) {
            pdo_ptr_store->set(vec_Args[i], vec_Args[i + 1]);
        }
        return P_OK;
    }

    if (str_Record.enm_Type == middlewares::WAL_RecordType::REC_DEL && vec_Args.size() == 1) {
        pdo_ptr_store->remove(vec_Args[0]);
        return P_OK;
    }

    LOG_ERR("record %" PRIu64 " has type %d with %zu arguments", str_Record.u64_Sequence,
            static_cast<int>(str_Record.enm_Type), vec_Args.size());
    return -P_EINVARG;
}

void PDO_OnSaved() {
    if (services::DMS_GetStatus() < 0) {
        services::NET_StopServer();
        return;
    }
    
    services::NET_Release(services::DMS_GetSavedSequence());
}

void PDO_Deinit() {
    pdo_ptr_store = nullptr;
}

}  // namespace pumpkin::applications
