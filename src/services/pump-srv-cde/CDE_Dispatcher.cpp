/**
 ******************************************************************************
 * @file    CDE_Dispatcher.cpp
 * @author  Shangjie Zheng
 * @brief   Command Dispatch Engine (CDE).
 *          This file provides functions to:
 *           + Validate a request and run it against a KvStore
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

#include "services/pump-srv-cde/CDE_Dispatcher.hpp"

#include <cstdint>
#include <string>

#include "CDE_Handlers.hpp"
#include "common/pump-cmn-log/LOG_Logger.hpp"
#include "common/pump-cmn-stat/STAT_Status.hpp"
#include "services/pump-srv-cde/CDE_Handlers.hpp"

LOG_MODULE_REGISTER(CDE, LOG_LEVEL_DBG)

namespace pumpkin::services {

namespace {
// ================================================================================================
// PRIVATE SCOPE
// ================================================================================================
/**
 * @brief Builds an RPL_ERROR reply.
 *
 * @param u32_RequestId The id of the request being answered.
 * @param int_Status    A positive P_E* code, sent as the status byte.
 * @param sz_Message    Error text for the client.
 *
 * @return The error reply.
 */
PwpReply cde_makeError(uint32_t u32_RequestId, int int_Status, const std::string& sz_Message) {
    PwpReply str_Reply;
    str_Reply.enm_Type      = PwpReplyType::RPL_ERROR;
    str_Reply.u8_Status     = static_cast<uint8_t>(int_Status);
    str_Reply.u32_RequestId = u32_RequestId;
    str_Reply.sz_Payload    = sz_Message;
    return str_Reply;
}

}  // namespace

// ================================================================================================
// GLOBAL SCOPE
// ================================================================================================
PwpReply CDE_ExecuteRequest(const PwpRequest& str_Request, applications::KvStore& obj_Store) {
    const uint32_t u32_Id = str_Request.u32_RequestId;

    const CDE_HandlerEntry* ptr_Entry = CDE_FindHandler(str_Request.enm_Opcode);
    if (ptr_Entry == nullptr) {
        LOG_DBG("rejected request %u: unknown opcode %d", u32_Id,
                static_cast<int>(str_Request.enm_Opcode));
        return cde_makeError(u32_Id, P_EINVARG, "Unknown opcode");
    }

    PwpReply    str_Reply;
    std::string sz_Error;
    str_Reply.u32_RequestId = u32_Id;

    /* Dispatch the request to the handler */
    const int int_Ret = ptr_Entry->ptr_Handler(str_Request, obj_Store, &str_Reply, &sz_Error);
    if (int_Ret < 0) {
        LOG_DBG("rejected %s request %u: %s", ptr_Entry->sz_Name, u32_Id, sz_Error.c_str());
        return cde_makeError(u32_Id, -int_Ret, sz_Error);
    }

    return str_Reply;
}

}  // namespace pumpkin::services
