/**
 ******************************************************************************
 * @file    CDE_Handlers.hpp
 * @author  Shangjie Zheng
 * @brief   Command Dispatch Engine (CDE): request handlers, internal to CDE.
 *          This file declares functions to:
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

#ifndef PUMPKIN_CDE_HANDLERS_HPP_
#define PUMPKIN_CDE_HANDLERS_HPP_

#include <string>

#include "applications/pump-app-eng/ENG_KvStore.hpp"
#include "services/pump-srv-pwp/PWP_Message.hpp"

namespace pumpkin::services {

/**
 * @brief Checks and runs one kind of request.
 *
 * @param str_Request The request; its opcode always matches the handler.
 * @param obj_Store   The store to read from or write to.
 * @param ptr_Reply   Receives the reply type and payload on success.
 * @param ptr_Error   Receives the error message when the request is rejected.
 *
 * @return P_OK on success; -P_EINVARG for a wrong argument count; -P_ERANGE for a key longer
 *         than PWP_MAX_KEY_SIZE.
 */
typedef int (*CDE_ptr_Handler_t)(const PwpRequest& str_Request, applications::KvStore& obj_Store,
                                 PwpReply* ptr_Reply, std::string* ptr_Error);

/* Row of the dispatch handler table */
struct CDE_HandlerEntry {
    PwpOpcode         enm_Opcode;
    const char*       sz_Name;  // for logs and error messages
    CDE_ptr_Handler_t ptr_Handler;
};

/**
 * @brief Finds the dispatch table row for an opcode.
 *
 * @param enm_Opcode The opcode of the request.
 *
 * @return The row, or nullptr for an unknown opcode.
 */
const CDE_HandlerEntry* CDE_FindHandler(PwpOpcode enm_Opcode);

}  // namespace pumpkin::services

#endif  // PUMPKIN_CDE_HANDLERS_HPP_
