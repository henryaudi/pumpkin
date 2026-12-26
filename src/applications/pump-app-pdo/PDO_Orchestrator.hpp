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

#ifndef PUMPKIN_PDO_ORCHESTRATOR_HPP_
#define PUMPKIN_PDO_ORCHESTRATOR_HPP_

#include "applications/pump-app-eng/ENG_KvStore.hpp"
#include "middlewares/pump-mid-wal/WAL_Codec.hpp"
#include "services/pump-srv-net/NET_TcpServer.hpp"

namespace pumpkin::applications {

/**
 * @brief Gives PDO the store that requests run on.
 *
 * @param ptr_Store The store. It must stay alive until PDO_Deinit() is called.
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
 * @brief DMS's record handler: applies one recovered change to the store.
 *
 * @param str_Record The change.
 *
 * @return P_OK; -P_ENOTINIT if PDO isn't initialized; -P_EINVARG if the change makes no sense.
 */
int PDO_OnRecover(const middlewares::WAL_Record& str_Record);

/**
 * @brief DMS's saved handler: releases the replies whose changes are saved. If saving failed, stops
 *        the server instead, so those clients never get an OK. Runs on the disk worker thread.
 */
void PDO_OnSaved();

/**
 * @brief Forgets the store. Call it after NET_DeinitServer(). Harmless if not initialized.
 */
void PDO_Deinit();

}  // namespace pumpkin::applications

#endif  // PUMPKIN_PDO_ORCHESTRATOR_HPP_
