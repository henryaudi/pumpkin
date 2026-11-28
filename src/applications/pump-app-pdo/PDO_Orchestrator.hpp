/**
 ******************************************************************************
 * @file    PDO_Orchestrator.hpp
 * @author  Shangjie Zheng
 * @brief   Pumpkin Data Orchestration (PDO): public interface.
 *          This file declares:
 *           + PDO_Init / PDO_Deinit: give PDO the store it runs requests on
 *           + PDO_OnReceive: NET's receive handler; turns a client's bytes into
 *             one request, runs it, and queues the reply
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

#ifndef PUMP_PDO_ORCHESTRATOR_HPP_
#define PUMP_PDO_ORCHESTRATOR_HPP_

#include "applications/pump-app-eng/ENG_KvStore.hpp"
#include "services/pump-srv-net/NET_TcpServer.hpp"

namespace pumpkin::applications {

/**
 * @brief Initialize the PDO with datastore which the requests would run against.
 *
 * @param ptr_Store The datastore. It must outlive PDO_Deinit().
 *
 * @return P_OK; -P_EALREADY if PDO is already initialized; -P_EINVARG for a NULL store.
 */
int PDO_Init(KvStore* ptr_Store);

/**
 * @brief NET's receive handler: answers at most one complete request from the client.
 *
 * @details Blank lines are skipped with no reply. An unfinished line longer than
 *          PWP_MAX_LINE_LENGTH gets an error reply and the client is closed. If a reply can't be
 *          queued, the client is closed (the request has already run). If PDO isn't initialized,
 *          the client is closed.
 *
 * @param u64_ConnId The connection that has input.
 */
void PDO_OnReceive(services::NetConnId_t u64_ConnId);

/**
 * @brief Forgets the store. Call it after NET_DeinitServer(). Harmless if not initialized.
 */
void PDO_Deinit();

}  // namespace pumpkin::applications

#endif // PUMP_PDO_ORCHESTRATOR_HPP_
