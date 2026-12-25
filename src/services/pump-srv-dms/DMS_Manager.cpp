/**
 ******************************************************************************
 * @file    DMS_Manager.cpp
 * @author  Shangjie Zheng
 * @brief   Disk Management Service (DMS).
 *          This file provides functions to:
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

#include "services/pump-srv-dms/DMS_Manager.hpp"

#include <fcntl.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <condition_variable>
#include <cstring>
#include <mutex>

#include "common/bytes/byteorder.hpp"
#include "common/log/logger.hpp"
#include "common/stat/status.hpp"

LOG_MODULE_REGISTER(DMS, LOG_LEVEL_DBG)

namespace pumpkin::services {

namespace {
// ================================================================================================
// PRIVATE SCOPE
// ================================================================================================
constexpr const char*          DMS_LOG_FILE_NAME                   = "pumpkin.wal";
constexpr size_t               DMS_FILE_MAGIC_SIZE                 = 4;
constexpr uint8_t              DMS_FILE_MAGIC[DMS_FILE_MAGIC_SIZE] = {'P', 'W', 'A', 'L'};
constexpr uint32_t             DMS_FILE_VERSION                    = 1;
constexpr size_t               DMS_FILE_HEADER_SIZE = DMS_FILE_MAGIC_SIZE + sizeof(uint32_t);
constexpr std::chrono::seconds DMS_SYNC_INTERVAL{1};
constexpr size_t               DMS_MAX_PENDING_SIZE = 64 * 1024 * 1024;

/* DMS Config - Set by DMS_Init() and DMS_Run(), and only read while the worker runs */
DMS_Config             dms_str_config;
int                    dms_fd_log       = -1;  // persistence off as default
DMS_SyncMode           dms_enm_syncMode = DMS_SyncMode::SYNC_EVERYSEC;
DMS_ptr_SavedHandler_t dms_ptr_onSaved  = nullptr;
pthread_t              dms_obj_worker{};
bool                   dms_bol_running = false;

/* Shared among threads: hold dms_obj_mutex */
std::mutex              dms_obj_mutex;
std::condition_variable dms_obj_wakeWorker;
std::vector<uint8_t>    dms_vec_pending;  // encoded records the worker hasn't taken yet
uint64_t                dms_u64_nextSequence = 1;
bool                    dms_bol_stop         = false;

/* Shared among threads: atomic */
std::atomic<uint64_t> dms_u64_savedSequence{0};  // Most recently saved sequence number
std::atomic<int>      dms_int_error{P_OK};

/* Used by the worker; by DMS_Init() and DMS_Deinit() while it isn't running */
bool                                  dms_bol_needsSync = false;
std::chrono::steady_clock::time_point dms_obj_lastSync;

/**
 * @brief Logs a failed system call. Call it right after the call fails.
 *
 * @param sz_Action The action that failed, used for logging.
 *
 * @return The negative P_E* code for errno.
 */
int dms_reportErrno(const char* sz_Action) {
    const int int_Errno = errno;
    LOG_ERR("%s failed: %s (errno %d)", sz_Action, std::strerror(int_Errno), int_Errno);
    return -STAT_MapErrno(int_Errno);
}

/**
 * @brief Forces a file's data onto the disk.
 *
 * @param fd_File The file descriptor of the file to sync.
 *
 * @return 0 on success, or a negative P_E* code on failure.
 */
int dms_syncFile(int fd_File) {
#ifdef __APPLE__
    /* On macOS fsync() only hands the data to the drive, which may keep it in its own cache for a
       while. F_FULLFSYNC also makes the drive write that cache out. Some filesystems don't
       support it; fsync() is the best we can do there */
    if (fcntl(fd_File, F_FULLFSYNC) == 0) {
        return P_OK;
    }
    if (errno != ENOTSUP && errno != EINVAL) {
        return dms_reportErrno("fcntl(F_FULLFSYNC)");
    }
#endif
    while (fsync(fd_File) == -1) {
        if (errno != EINTR) {
            return dms_reportErrno("fsync()");
        }
    }

    return P_OK;
}

/**
 * @brief Writes all the bytes to the end of a file.
 *
 * @param fd_File    The file descriptor of the file to write to.
 * @param ptr_Src    Pointer to the source buffer containing the data to write.
 * @param siz_Length The number of bytes to write from the source buffer.
 *
 * @return 0 on success, or a negative P_E* code on failure.
 */
int dms_writeAll(int fd_File, const uint8_t* ptr_Src, size_t siz_Length) {
    size_t siz_BytesWritten = 0;
    while (siz_BytesWritten < siz_Length) {
        const ssize_t ssiz_Written =
            write(fd_File, ptr_Src + siz_BytesWritten, siz_Length - siz_BytesWritten);
        if (ssiz_Written == -1) {
            if (errno == EINTR) {
                continue;
            }
            return dms_reportErrno("write()");
        }
        siz_BytesWritten += static_cast<size_t>(ssiz_Written);
    }
    return P_OK;
}

/**
 * @brief Starts an empty log: writes the file header, then syncs the file and its directory.
 *
 * @param fd_Log The file descriptor of the log file to create.
 * @param sz_Dir The directory containing the log file, used for syncing the directory.
 *
 * @return 0 on success, or a negative P_E* code on failure.
 */
int dms_createLog(int fd_Log, const std::string& sz_Dir) {
    /* Empty the log file before writing new content */
    if (ftruncate(fd_Log, 0) == -1) {
        return dms_reportErrno("ftruncate()");
    }

    /* Append file header */
    uint8_t arr_Header[DMS_FILE_HEADER_SIZE];
    std::memcpy(arr_Header, DMS_FILE_MAGIC, DMS_FILE_MAGIC_SIZE);
    BYTES_PutLe32(arr_Header + DMS_FILE_MAGIC_SIZE, DMS_FILE_VERSION);
    int int_Ret = dms_writeAll(fd_Log, arr_Header, DMS_FILE_HEADER_SIZE);
    if (int_Ret < 0) {
        return int_Ret;
    }
    /* Sync the log file to ensure all data is written to disk */
    int_Ret = dms_syncFile(fd_Log);
    if (int_Ret < 0) {
        return int_Ret;
    }
    /* Sync the directory to ensure log file name in the path is synced to disk */
    const int fd_Dir = open(sz_Dir.c_str(), O_RDONLY | O_DIRECTORY);
    if (fd_Dir == -1) {
        return dms_reportErrno("open(directory)");
    }
    int_Ret = dms_syncFile(fd_Dir);
    close(fd_Dir);

    return int_Ret;
}

/**
 * @brief Checks that a log starts with the Pumpkin magic and a version this build can read. Logs
 *        the reason if it doesn't.
 *
 * @param ptr_Data Pointer to the start of the log file's contents.
 * @param siz_Size The number of bytes at ptr_Data.
 *
 * @return true if the header is valid, false otherwise.
 */
bool dms_isValidHeader(const uint8_t* ptr_Data, size_t siz_Size) {
    if (siz_Size < DMS_FILE_HEADER_SIZE) {
        LOG_CRT("%s is too short to hold a header", DMS_LOG_FILE_NAME);
        return false;
    }

    /* Check header magic bytes */
    if (std::memcmp(ptr_Data, DMS_FILE_MAGIC, DMS_FILE_MAGIC_SIZE) != 0) {
        LOG_CRT("%s is not a Pumpkin log", DMS_LOG_FILE_NAME);
        return false;
    }

    /* Check header version */
    const uint32_t u32_Version = BYTES_GetLe32(ptr_Data + DMS_FILE_MAGIC_SIZE);
    if (u32_Version != DMS_FILE_VERSION) {
        LOG_CRT("%s has format version %" PRIu32 ", but this build reads version %" PRIu32,
                DMS_LOG_FILE_NAME, u32_Version, DMS_FILE_VERSION);
        return false;
    }

    return true;
}

/**
 * @brief Checks if there is a later WAL record in the given buffer.
 *
 * @param ptr_Src    Pointer to the source buffer where invalid WAL records may exist.
 * @param siz_Remain The number of bytes from the ptr_Src to the end of the source buffer.
 *
 * @return true if there is a later record, false otherwise.
 */
bool dms_hasLaterRecord(const uint8_t* ptr_Src, size_t siz_Remain) {
    middlewares::WAL_Record str_Record;

    for (size_t i = 1; i < siz_Remain; i++) {
        if (middlewares::WAL_DecodeRecord(ptr_Src + i, siz_Remain - i, &str_Record) > 0 &&
            str_Record.u64_Sequence > dms_u64_nextSequence) {
            return true;
        }
    }

    return false;
}

/**
 * @brief Hands every good record to the handler.
 *
 * @param ptr_Data      Pointer to the buffer containing WAL records.
 * @param siz_Size      Size of the buffer pointed to by ptr_Data.
 * @param ptr_OnRecord  Callback function to handle each valid record.
 * @param ptr_ValidTail Receives the offset just after the last valid record.
 *
 * @return P_OK if replay is successful, or a negative error code otherwise.
 */
int dms_replay(const uint8_t* ptr_Data, size_t siz_Size, DMS_ptr_RecordHandler_t ptr_OnRecord,
               size_t* ptr_ValidTail) {
    if (!dms_isValidHeader(ptr_Data, siz_Size)) {
        return -P_EINVARG;
    }

    size_t siz_Offset = DMS_FILE_HEADER_SIZE;
    while (siz_Offset < siz_Size) {
        middlewares::WAL_Record str_Record;
        const int               int_RecordBytes = middlewares::WAL_DecodeRecord(
            ptr_Data + siz_Offset, siz_Size - siz_Offset, &str_Record);
        if (int_RecordBytes <= 0) {
            goto check_tail;  // unfinished or damaged record
        }
        if (str_Record.u64_Sequence != dms_u64_nextSequence) {
            LOG_CRT("log damaged at byte %zu: expected record %" PRIu64 ", found %" PRIu64,
                    siz_Offset, dms_u64_nextSequence, str_Record.u64_Sequence);
            return -P_EINVARG;
        }

        const int int_Ret = ptr_OnRecord(str_Record);
        if (int_Ret < 0) {
            LOG_CRT("record %" PRIu64 " could not be applied: %s", str_Record.u64_Sequence,
                    STAT_ToString(-int_Ret));
            return int_Ret;
        }

        dms_u64_nextSequence++;
        siz_Offset += static_cast<size_t>(int_RecordBytes);
    }

check_tail:
    if (siz_Offset < siz_Size && dms_hasLaterRecord(ptr_Data + siz_Offset, siz_Size - siz_Offset)) {
        LOG_CRT("log damaged at byte %zu, with valid records after it; not starting", siz_Offset);
        return -P_EINVARG;
    }

    *ptr_ValidTail = siz_Offset;
    return P_OK;
}

/**
 * @brief Recovers an opened log file, or starts a new one if it is empty.
 *
 * @param fd_Log       The file descriptor of the open log file.
 * @param sz_Dir       The directory containing the log file.
 * @param ptr_OnRecord Called once per recovered change.
 *
 * @return P_OK, or a negative P_E* code on failure.
 */
int dms_loadLog(int fd_Log, const std::string& sz_Dir, DMS_ptr_RecordHandler_t ptr_OnRecord) {
    /* Get file stat */
    struct stat str_Stat{};
    if (fstat(fd_Log, &str_Stat) == -1) {
        return dms_reportErrno("fstat()");
    }

    /* Check if the file has existing header */
    const size_t siz_Size = static_cast<size_t>(str_Stat.st_size);
    if (siz_Size < DMS_FILE_HEADER_SIZE) {
        return dms_createLog(fd_Log, sz_Dir);
    }

    /* Map fd_Log into memory */
    void* ptr_MappedLog = mmap(nullptr, siz_Size, PROT_READ, MAP_PRIVATE, fd_Log, 0);
    if (ptr_MappedLog == MAP_FAILED) {
        return dms_reportErrno("mmap()");
    }

    /* Handle the records in the mapped log file */
    size_t    siz_ValidLogTail = 0;
    const int int_Ret          = dms_replay(static_cast<const uint8_t*>(ptr_MappedLog), siz_Size,
                                            ptr_OnRecord, &siz_ValidLogTail);
    munmap(ptr_MappedLog, siz_Size);  // Remove the memory mapping of the log file
    if (int_Ret < 0) {
        return int_Ret;
    }

    if (siz_ValidLogTail < siz_Size) {
        LOG_WRN("dropping %zu bytes of an unfinished write at the end of the log",
                siz_Size - siz_ValidLogTail);

        /* Cut off a record that was only partly written when the last run ended */
        if (ftruncate(fd_Log, static_cast<off_t>(siz_ValidLogTail)) == -1) {
            return dms_reportErrno("ftruncate()");
        }
    }

    LOG_INF("recovered %" PRIu64 " changes", dms_u64_nextSequence - 1);

    return dms_syncFile(fd_Log);
}

/**
 * @brief Writes a batch of records, then syncs if asked to.
 *
 * @param vec_Batch The encoded records; may be empty if only a sync is due.
 * @param bol_Sync  true to force the written records onto the disk.
 *
 * @return P_OK, or a negative P_E* code on failure.
 */
int dms_saveBatch(const std::vector<uint8_t>& vec_Batch, bool bol_Sync) {
    if (!vec_Batch.empty()) {
        const int int_Ret = dms_writeAll(dms_fd_log, vec_Batch.data(), vec_Batch.size());
        if (int_Ret < 0) {
            return int_Ret;
        }
        dms_bol_needsSync = true;
    }

    if (bol_Sync && dms_bol_needsSync) {
        const int int_Ret = dms_syncFile(dms_fd_log);
        if (int_Ret < 0) {
            return int_Ret;
        }

        dms_bol_needsSync = false;
        dms_obj_lastSync  = std::chrono::steady_clock::now();
    }

    return P_OK;
}

/**
 * @brief Tells if the sync mode asks for a sync now.
 *
 * @return true if a sync is due, false otherwise.
 */
bool dms_isSyncDue() {
    if (dms_enm_syncMode == DMS_SyncMode::SYNC_EVERYSEC) {
        return std::chrono::steady_clock::now() - dms_obj_lastSync >= DMS_SYNC_INTERVAL;
    }
    return dms_enm_syncMode == DMS_SyncMode::SYNC_ALWAYS;
}

/**
 * @brief Waits for work, then takes everything that is queued.
 *
 * @param ptr_Batch        Receives the records; empty if only a sync is due.
 * @param ptr_LastSequence Receives the number of the last record taken.
 *
 * @return true if there is work to do, false when the worker must stop.
 */
bool dms_takeBatch(std::vector<uint8_t>* ptr_Batch, uint64_t* ptr_LastSequence) {
    const auto fn_HasWork = [] { return dms_bol_stop || !dms_vec_pending.empty(); };

    std::unique_lock<std::mutex> obj_Lock(dms_obj_mutex);
    if (dms_bol_needsSync && dms_enm_syncMode == DMS_SyncMode::SYNC_EVERYSEC) {
        dms_obj_wakeWorker.wait_until(obj_Lock, dms_obj_lastSync + DMS_SYNC_INTERVAL, fn_HasWork);
    } else {
        dms_obj_wakeWorker.wait(obj_Lock, fn_HasWork);
    }

    if (dms_bol_stop) {
        return false;  // DMS_Deinit() saves what's left
    }

    ptr_Batch->clear();
    /* Take the ownership of the pending batch, dms_vec_pending will be empty afterwards */
    ptr_Batch->swap(dms_vec_pending);
    *ptr_LastSequence = dms_u64_nextSequence - 1;

    return true;
}

/**
 * @brief The disk worker thread: saves one batch after another until stopped, or until one fails.
 *
 * @param ptr_Unused Not used; pthread_create() requires it.
 *
 * @return Always nullptr; pthread_create() requires a return value.
 */
void* dms_runWorker([[maybe_unused]] void* ptr_Unused) {
    std::vector<uint8_t> vec_Batch;
    uint64_t             u64_LastSequence = 0;

    while (dms_takeBatch(&vec_Batch, &u64_LastSequence)) {
        const int int_Ret = dms_saveBatch(vec_Batch, dms_isSyncDue());
        if (int_Ret < 0) {
            LOG_CRT("changes can no longer be saved: %s", STAT_ToString(-int_Ret));
            dms_int_error.store(int_Ret);
            dms_ptr_onSaved();
            break;
        }

        if (!vec_Batch.empty()) {
            dms_u64_savedSequence.store(u64_LastSequence);
            dms_ptr_onSaved();
        }
    }

    return nullptr;
}
}  // namespace

// ================================================================================================
// GLOBAL SCOPE
// ================================================================================================
int DMS_SetDir(const char* sz_Dir) {
    if (sz_Dir == nullptr || sz_Dir[0] == '\0') {
        return -P_EINVARG;
    }

    dms_str_config.sz_Dir = sz_Dir;
    return P_OK;
}

int DMS_SetSyncMode(DMS_SyncMode enm_SyncMode) {
    dms_str_config.enm_SyncMode = enm_SyncMode;
    return P_OK;
}

int DMS_ParseSyncMode(const char* sz_Text, DMS_SyncMode* ptr_Mode) {
    if (sz_Text == nullptr || ptr_Mode == nullptr) {
        return -P_EINVARG;
    }

    if (std::strcmp(sz_Text, "always") == 0) {
        *ptr_Mode = DMS_SyncMode::SYNC_ALWAYS;
    } else if (std::strcmp(sz_Text, "everysec") == 0) {
        *ptr_Mode = DMS_SyncMode::SYNC_EVERYSEC;
    } else if (std::strcmp(sz_Text, "no") == 0) {
        *ptr_Mode = DMS_SyncMode::SYNC_NO;
    } else {
        return -P_EINVARG;
    }
    return P_OK;
}

int DMS_Init(const DMS_Config& str_Config, DMS_ptr_RecordHandler_t ptr_OnRecord) {
    if (dms_fd_log != -1) {
        LOG_WRN("DMS_Init() called while the log is already open");
        return -P_EALREADY;
    }
    if (ptr_OnRecord == nullptr) {
        LOG_ERR("DMS_Init() called with a NULL record handler");
        return -P_EINVARG;
    }

    /* Set up the DMS */
    dms_enm_syncMode     = str_Config.enm_SyncMode;
    dms_u64_nextSequence = 1;
    dms_bol_stop         = false;
    dms_bol_needsSync    = false;
    dms_obj_lastSync     = std::chrono::steady_clock::now();
    dms_vec_pending.clear();
    dms_u64_savedSequence.store(0);
    dms_int_error.store(P_OK);

    if (str_Config.sz_Dir.empty()) {
        LOG_INF("persistence is off; use --dir to turn it on");
        return P_OK;
    }

    /* Open the log file */
    const std::string sz_Path = str_Config.sz_Dir + "/" + DMS_LOG_FILE_NAME;
    LOG_INF("opening %s", sz_Path.c_str());

    const int fd_Log = open(sz_Path.c_str(), O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd_Log == -1) {
        return dms_reportErrno("open(log)");
    }

    /* X-lock the log file */
    if (flock(fd_Log, LOCK_EX | LOCK_NB) == -1) {
        const int int_Ret = dms_reportErrno("flock() (is another server using this directory?)");
        close(fd_Log);
        return int_Ret;
    }

    const int int_Ret = dms_loadLog(fd_Log, str_Config.sz_Dir, ptr_OnRecord);
    if (int_Ret < 0) {
        close(fd_Log);
        return int_Ret;
    }

    dms_u64_savedSequence.store(dms_u64_nextSequence - 1);
    dms_fd_log = fd_Log;

    return P_OK;
}

int DMS_Run(DMS_ptr_SavedHandler_t ptr_OnSaved) {
    if (ptr_OnSaved == nullptr) {
        LOG_ERR("DMS_Run() called with a NULL handler");
        return -P_EINVARG;
    }
    if (dms_fd_log == -1) {
        return P_OK;
    }
    if (dms_bol_running) {
        LOG_WRN("DMS_Run() called while the disk worker is already running");
        return -P_EALREADY;
    }

    dms_ptr_onSaved = ptr_OnSaved;

    const int int_Error = pthread_create(&dms_obj_worker, nullptr, dms_runWorker, nullptr);
    if (int_Error != 0) {
        LOG_ERR("pthread_create() failed: %s (errno %d)", std::strerror(int_Error), int_Error);
        return -STAT_MapErrno(int_Error);
    }

    dms_bol_running = true;
    return P_OK;
}

int DMS_CheckReady() {
    if (dms_fd_log == -1) {
        return P_OK;
    }
    const int int_Error = dms_int_error.load();
    if (int_Error != P_OK) {
        return int_Error;
    }

    size_t siz_Pending = 0;
    dms_obj_mutex.lock();
    siz_Pending = dms_vec_pending.size();
    dms_obj_mutex.unlock();

    return (siz_Pending < DMS_MAX_PENDING_SIZE) ? P_OK : -P_ENOMEM;
}

int DMS_Append(middlewares::WAL_RecordType enm_Type, const std::vector<std::string>& vec_Args,
               uint64_t* ptr_Sequence) {
    if (ptr_Sequence == nullptr) {
        return -P_EINVARG;
    }

    *ptr_Sequence = 0;
    if (dms_fd_log == -1) {
        return P_OK;
    }
    const int int_Error = dms_int_error.load();
    if (int_Error != P_OK) {
        return int_Error;
    }

    dms_obj_mutex.lock();
    const int int_Ret =
        middlewares::WAL_EncodeRecord(dms_u64_nextSequence, enm_Type, vec_Args, &dms_vec_pending);
    if (int_Ret < 0) {
        dms_obj_mutex.unlock();
        LOG_ERR("change could not be queued: %s", STAT_ToString(-int_Ret));
        return int_Ret;
    }
    *ptr_Sequence = dms_u64_nextSequence++;
    dms_obj_mutex.unlock();

    dms_obj_wakeWorker.notify_one();
    return P_OK;
}

const DMS_Config& DMS_GetConfig() {
    return dms_str_config;
}

uint64_t DMS_GetSavedSequence() {
    return dms_u64_savedSequence.load();
}

int DMS_GetStatus() {
    return dms_int_error.load();
}

void DMS_Deinit() {
    if (dms_fd_log == -1) {
        return;
    }

    if (dms_bol_running) {
        dms_obj_mutex.lock();
        dms_bol_stop = true;
        dms_obj_mutex.unlock();

        dms_obj_wakeWorker.notify_one();
        pthread_join(dms_obj_worker, nullptr);
        dms_bol_running = false;
    }

    if (dms_int_error.load() == P_OK) {
        const int int_Ret = dms_saveBatch(dms_vec_pending, true);
        if (int_Ret < 0) {
            LOG_CRT("the last changes may not be on disk");
            dms_int_error.store(int_Ret);
            goto deinit_cleanup;
        }
        dms_u64_savedSequence.store(dms_u64_nextSequence - 1);
    }
deinit_cleanup:
    close(dms_fd_log);
    dms_fd_log = -1;
    dms_vec_pending.clear();
}

}  // namespace pumpkin::services
