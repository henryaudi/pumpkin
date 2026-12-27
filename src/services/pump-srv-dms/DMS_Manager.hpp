/**
 ******************************************************************************
 * @file    DMS_Manager.hpp
 * @author  Shangjie Zheng
 * @brief   Disk Management Service (DMS): public interface.
 *          This file declares functions to:
 *           + Configure the data directory and the sync mode
 *           + Open the log and recover the changes in it
 *           + Queue changes for the disk worker, without waiting for the disk
 *           + Tell which changes are saved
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

#ifndef PUMPKIN_DMS_MANAGER_HPP_
#define PUMPKIN_DMS_MANAGER_HPP_

#include <cstdint>
#include <string>
#include <vector>

#include "middlewares/pump-mid-wal/WAL_Codec.hpp"

namespace pumpkin::services {

enum class DMS_SyncMode {
    SYNC_ALWAYS,    // every batch
    SYNC_EVERYSEC,  // every second
    SYNC_NO,        // when the OS decides
};

struct DMS_Config {
    std::string  sz_Dir;  // empty = persistence is off
    DMS_SyncMode enm_SyncMode = DMS_SyncMode::SYNC_EVERYSEC;
};

/**
 * @brief Applies one recovered change.
 *
 * @param str_Record The recovered WAL record to be applied.
 *
 * @return P_OK, or a negative P_E* code to stop the recovery.
 */
typedef int (*DMS_ptr_RecordHandler_t)(const middlewares::WAL_Record& str_Record);

/**
 * @brief Tells the caller that more changes are saved, or that saving failed.
 *
 * @details Runs on the disk worker thread: only wake the thread that needs to know.
 */
typedef void (*DMS_ptr_SavedHandler_t)();

/**
 * @brief Sets the directory the log is kept in. It must already exist.
 *
 * @param sz_Dir The path of the directory.
 *
 * @return P_OK; -P_EINVARG for a NULL or empty path.
 */
int DMS_SetDir(const char* sz_Dir);

/**
 * @brief Sets the sync mode.
 *
 * @param enm_SyncMode The mode.
 *
 * @return P_OK.
 */
int DMS_SetSyncMode(DMS_SyncMode enm_SyncMode);

/**
 * @brief Reads a sync mode name: "always", "everysec" or "no".
 *
 * @param sz_Text  The name.
 * @param ptr_Mode Receives the mode.
 *
 * @return P_OK; -P_EINVARG for a NULL pointer or an unknown name.
 */
int DMS_ParseSyncMode(const char* sz_Text, DMS_SyncMode* ptr_Mode);

/**
 * @brief Retrieves the current DMS configuration.
 *
 * @return The current DMS configuration.
 */
const DMS_Config& DMS_GetConfig();

/**
 * @brief Opens the log and hands every change in it to a handler, oldest first.
 *
 * @details An unfinished record at the end is cut off with a warning. Damage followed by good
 *          records is an error. With an empty directory, persistence stays off.
 *
 * @param str_Config   The directory and sync mode.
 * @param ptr_OnRecord Called once per recovered change.
 *
 * @return P_OK; -P_EALREADY if already open; -P_EINVARG for a NULL handler or a damaged log;
 *         another negative P_E* code if a file operation failed or the log is in use.
 */
int DMS_Init(const DMS_Config& str_Config, DMS_ptr_RecordHandler_t ptr_OnRecord);

/**
 * @brief Starts the disk worker thread. Does nothing if persistence is off.
 *
 * @param ptr_OnSaved Called after each saved batch, and once if saving fails.
 *
 * @return P_OK; -P_EINVARG for a NULL handler; -P_EALREADY if already running; another negative
 *         P_E* code if the thread could not be created.
 */
int DMS_Run(DMS_ptr_SavedHandler_t ptr_OnSaved);

/**
 * @brief Tells if a change can be queued now.
 *
 * @return P_OK, also if persistence is off; -P_ENOMEM if too much is waiting for the disk; the
 *         failure if saving has failed.
 */
int DMS_CheckReady();

/**
 * @brief Queues one change for the disk worker. Never waits for the disk.
 *
 * @details Safe to call from several threads. Changes to one key must come from one thread, or
 *          their order in the log may differ from their order in memory.
 *
 * @param enm_Type     The kind of change.
 * @param vec_Args     The keys and values.
 * @param ptr_Sequence Receives the change's number; 0 if persistence is off.
 *
 * @return P_OK; -P_EINVARG for a NULL pointer; -P_ERANGE if the change is too large; the failure
 *         if saving has failed.
 */
int DMS_Append(middlewares::WAL_RecordType enm_Type, const std::vector<std::string>& vec_Args,
               uint64_t* ptr_Sequence);

/**
 * @brief Get the number of the last saved change; all earlier ones are saved too.
 *
 * @return The number of the last saved change; 0 if persistence is off.
 */
uint64_t DMS_GetSavedSequence();

/**
 * @brief Tells if saving still works. A failure is final.
 *
 * @return P_OK, also if persistence is off; the negative P_E* code that stopped saving otherwise.
 */
int DMS_GetStatus();

/**
 * @brief Stops the disk worker, saves and syncs what is left, then closes the log. Harmless if it
 *        isn't open. No other thread may be using DMS.
 */
void DMS_Deinit();

}  // namespace pumpkin::services

#endif  // PUMPKIN_DMS_MANAGER_HPP_
