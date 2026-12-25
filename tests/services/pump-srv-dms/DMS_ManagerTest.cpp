/**
 ******************************************************************************
 * @file    DMS_ManagerTest.cpp
 * @author  Shangjie Zheng
 * @brief   Unit tests for the Disk Management Service (DMS), on real files.
 *          This file tests:
 *           + Settings: directory and sync mode
 *           + Recovery: restarts, unfinished writes, damaged logs, wrong headers
 *           + Saving: sync modes, several threads, limits, a full disk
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
#include <gtest/gtest.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "common/log/logger.hpp"
#include "common/stat/status.hpp"

namespace pumpkin::services {
namespace {

using middlewares::WAL_Record;
using middlewares::WAL_RecordType;

/* "PWAL", then version 1. Spelled out so that a change to the file format fails a test */
const std::string DMS_TEST_HEADER("PWAL\x01\x00\x00\x00", 8);

/* DMS handlers are plain functions, so what they receive is kept here. Reset by SetUp() */
std::vector<WAL_Record> dms_vec_recovered;
std::atomic<int>        dms_int_savedCalls{0};

/**
 * @brief Record handler: keeps the record.
 *
 * @param str_Record The recovered record.
 *
 * @return P_OK.
 */
int dms_keepRecord(const WAL_Record& str_Record) {
    dms_vec_recovered.push_back(str_Record);
    return P_OK;
}

/**
 * @brief Record handler: refuses every record.
 *
 * @param str_Record Not used.
 *
 * @return -P_ENOMEM.
 */
int dms_refuseRecord([[maybe_unused]] const WAL_Record& str_Record) {
    return -P_ENOMEM;
}

/** @brief Saved handler: counts the calls. */
void dms_countSaved() {
    dms_int_savedCalls++;
}

/**
 * @brief Waits up to 5 seconds for a condition.
 *
 * @param fn_IsDone Returns true once the condition holds.
 *
 * @return true if the condition holds, false if the time ran out.
 */
template <typename Condition>
bool dms_waitFor(Condition fn_IsDone) {
    const auto obj_Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!fn_IsDone()) {
        if (std::chrono::steady_clock::now() >= obj_Deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

/* Gives each test its own empty directory */
class DmsManagerTest : public ::testing::Test {
protected:
    void SetUp() override {
        LOG_Init("info");
        dms_vec_recovered.clear();
        dms_int_savedCalls = 0;

        std::string sz_Template = ::testing::TempDir() + "pump-dms-XXXXXX";
        ASSERT_NE(mkdtemp(sz_Template.data()), nullptr);
        m_str_config.sz_Dir       = sz_Template;
        m_str_config.enm_SyncMode = DMS_SyncMode::SYNC_NO;
        m_sz_logPath              = sz_Template + "/pumpkin.wal";
    }

    void TearDown() override {
        DMS_Deinit();
        if (!m_str_config.sz_Dir.empty()) {
            std::filesystem::remove_all(m_str_config.sz_Dir);
        }
    }

    /**
     * @brief Opens the log, as a server start would.
     *
     * @return What DMS_Init() returned.
     */
    int start() {
        dms_vec_recovered.clear();
        return DMS_Init(m_str_config, dms_keepRecord);
    }

    /**
     * @brief Saves "SET k<i> v<i>" for i = 1 to a count, in one run of the service.
     *
     * @param int_Count Number of changes.
     */
    void saveKeys(int int_Count) {
        ASSERT_EQ(start(), P_OK);
        for (int i = 1; i <= int_Count; i++) {
            uint64_t u64_Sequence = 0;
            ASSERT_EQ(DMS_Append(WAL_RecordType::REC_SET,
                                 {"k" + std::to_string(i), "v" + std::to_string(i)}, &u64_Sequence),
                      P_OK);
        }
        DMS_Deinit();
    }

    /**
     * @brief Reads the whole log file.
     *
     * @return The file's bytes.
     */
    std::string readLog() const {
        std::ifstream obj_File(m_sz_logPath, std::ios::binary);
        return {std::istreambuf_iterator<char>(obj_File), std::istreambuf_iterator<char>()};
    }

    /**
     * @brief Replaces the log file.
     *
     * @param sz_Bytes The new contents.
     */
    void writeLog(const std::string& sz_Bytes) const {
        std::ofstream obj_File(m_sz_logPath, std::ios::binary | std::ios::trunc);
        obj_File << sz_Bytes;
    }

    DMS_Config  m_str_config;
    std::string m_sz_logPath;
};

// ---- Settings -----------------------------------------------------------------------------------

TEST(DmsSettings, ParsesSyncModeNames) {
    DMS_SyncMode enm_Mode = DMS_SyncMode::SYNC_NO;
    EXPECT_EQ(DMS_ParseSyncMode("always", &enm_Mode), P_OK);
    EXPECT_EQ(enm_Mode, DMS_SyncMode::SYNC_ALWAYS);
    EXPECT_EQ(DMS_ParseSyncMode("everysec", &enm_Mode), P_OK);
    EXPECT_EQ(enm_Mode, DMS_SyncMode::SYNC_EVERYSEC);
    EXPECT_EQ(DMS_ParseSyncMode("no", &enm_Mode), P_OK);
    EXPECT_EQ(enm_Mode, DMS_SyncMode::SYNC_NO);

    EXPECT_EQ(DMS_ParseSyncMode("Always", &enm_Mode), -P_EINVARG);
    EXPECT_EQ(DMS_ParseSyncMode("", &enm_Mode), -P_EINVARG);
    EXPECT_EQ(DMS_ParseSyncMode(nullptr, &enm_Mode), -P_EINVARG);
    EXPECT_EQ(DMS_ParseSyncMode("no", nullptr), -P_EINVARG);
    EXPECT_EQ(enm_Mode, DMS_SyncMode::SYNC_NO);  // failures leave it alone
}

TEST(DmsSettings, KeepsWhatWasSet) {
    EXPECT_TRUE(DMS_Config{}.sz_Dir.empty());  // persistence is off unless asked for

    EXPECT_EQ(DMS_SetDir("/some/dir"), P_OK);
    EXPECT_EQ(DMS_SetSyncMode(DMS_SyncMode::SYNC_ALWAYS), P_OK);
    EXPECT_EQ(DMS_SetDir(""), -P_EINVARG);
    EXPECT_EQ(DMS_SetDir(nullptr), -P_EINVARG);
    EXPECT_EQ(DMS_GetConfig().sz_Dir, "/some/dir");  // failures leave it alone
    EXPECT_EQ(DMS_GetConfig().enm_SyncMode, DMS_SyncMode::SYNC_ALWAYS);
}

// ---- Persistence off ----------------------------------------------------------------------------

TEST_F(DmsManagerTest, WithoutADirectoryNothingIsSaved) {
    uint64_t u64_Sequence = 99;
    ASSERT_EQ(DMS_Init(DMS_Config{}, dms_keepRecord), P_OK);
    ASSERT_EQ(DMS_Run(dms_countSaved), P_OK);

    EXPECT_EQ(DMS_CheckReady(), P_OK);
    EXPECT_EQ(DMS_Append(WAL_RecordType::REC_SET, {"k", "v"}, &u64_Sequence), P_OK);
    EXPECT_EQ(u64_Sequence, 0U);
    EXPECT_EQ(DMS_GetSavedSequence(), 0U);
    EXPECT_EQ(DMS_GetStatus(), P_OK);

    DMS_Deinit();
    EXPECT_EQ(dms_int_savedCalls, 0);
    EXPECT_FALSE(std::filesystem::exists(m_sz_logPath));
}

// ---- Wrong use ----------------------------------------------------------------------------------

TEST_F(DmsManagerTest, RefusesWrongCalls) {
    EXPECT_EQ(DMS_Init(m_str_config, nullptr), -P_EINVARG);
    ASSERT_EQ(start(), P_OK);
    EXPECT_EQ(start(), -P_EALREADY);

    EXPECT_EQ(DMS_Run(nullptr), -P_EINVARG);
    ASSERT_EQ(DMS_Run(dms_countSaved), P_OK);
    EXPECT_EQ(DMS_Run(dms_countSaved), -P_EALREADY);

    EXPECT_EQ(DMS_Append(WAL_RecordType::REC_SET, {"k", "v"}, nullptr), -P_EINVARG);

    DMS_Deinit();
    DMS_Deinit();  // harmless
}

TEST_F(DmsManagerTest, MissingDirectoryFails) {
    DMS_Config str_Config = m_str_config;
    str_Config.sz_Dir += "/missing";
    EXPECT_LT(DMS_Init(str_Config, dms_keepRecord), 0);
}

TEST_F(DmsManagerTest, LogInUseFails) {
    /* A second lock on the file conflicts even inside one process, so this stands in for another
       server */
    const int fd_Other = open(m_sz_logPath.c_str(), O_RDWR | O_CREAT, 0600);
    ASSERT_NE(fd_Other, -1);
    ASSERT_EQ(flock(fd_Other, LOCK_EX | LOCK_NB), 0);
    EXPECT_LT(start(), 0);

    close(fd_Other);  // also unlocks
    EXPECT_EQ(start(), P_OK);
}

// ---- Recovery -----------------------------------------------------------------------------------

TEST_F(DmsManagerTest, NewLogHoldsOnlyTheHeader) {
    ASSERT_EQ(start(), P_OK);
    EXPECT_TRUE(dms_vec_recovered.empty());
    EXPECT_EQ(DMS_GetSavedSequence(), 0U);
    EXPECT_EQ(readLog(), DMS_TEST_HEADER);
}

TEST_F(DmsManagerTest, RestartRecoversChangesInOrder) {
    uint64_t u64_Sequence = 0;
    ASSERT_EQ(start(), P_OK);
    ASSERT_EQ(DMS_Run(dms_countSaved), P_OK);
    ASSERT_EQ(DMS_Append(WAL_RecordType::REC_SET, {"a", "1"}, &u64_Sequence), P_OK);
    EXPECT_EQ(u64_Sequence, 1U);
    ASSERT_EQ(DMS_Append(WAL_RecordType::REC_DEL, {"a"}, &u64_Sequence), P_OK);
    EXPECT_EQ(u64_Sequence, 2U);
    DMS_Deinit();

    ASSERT_EQ(start(), P_OK);
    ASSERT_EQ(dms_vec_recovered.size(), 2U);
    EXPECT_EQ(dms_vec_recovered[0].enm_Type, WAL_RecordType::REC_SET);
    EXPECT_EQ(dms_vec_recovered[0].vec_Args, (std::vector<std::string>{"a", "1"}));
    EXPECT_EQ(dms_vec_recovered[1].enm_Type, WAL_RecordType::REC_DEL);
    EXPECT_EQ(dms_vec_recovered[1].vec_Args, (std::vector<std::string>{"a"}));
    EXPECT_EQ(DMS_GetSavedSequence(), 2U);

    /* Numbering goes on where the last run stopped */
    ASSERT_EQ(DMS_Append(WAL_RecordType::REC_SET, {"b", "2"}, &u64_Sequence), P_OK);
    EXPECT_EQ(u64_Sequence, 3U);
    DMS_Deinit();

    ASSERT_EQ(start(), P_OK);
    EXPECT_EQ(dms_vec_recovered.size(), 3U);
}

TEST_F(DmsManagerTest, UnfinishedLastRecordIsCutOff) {
    saveKeys(2);
    const std::string sz_TwoRecords = readLog();
    std::filesystem::remove(m_sz_logPath);
    saveKeys(3);
    const std::string sz_ThreeRecords = readLog();

    /* A crash can stop the third record's write after any byte */
    for (size_t i = sz_TwoRecords.size() + 1; i < sz_ThreeRecords.size(); i++) {
        writeLog(sz_ThreeRecords.substr(0, i));
        ASSERT_EQ(start(), P_OK) << "cut at byte " << i;
        EXPECT_EQ(dms_vec_recovered.size(), 2U) << "cut at byte " << i;
        DMS_Deinit();
        EXPECT_EQ(readLog(), sz_TwoRecords) << "cut at byte " << i;
    }
}

TEST_F(DmsManagerTest, DamageBeforeGoodRecordsFails) {
    saveKeys(3);
    std::string sz_Log = readLog();
    sz_Log[DMS_TEST_HEADER.size() + middlewares::WAL_HEADER_SIZE] ^= 0x01;  // in record 1
    writeLog(sz_Log);

    EXPECT_EQ(start(), -P_EINVARG);
    EXPECT_EQ(readLog(), sz_Log);  // left as it was, for repair
}

TEST_F(DmsManagerTest, MissingRecordFails) {
    saveKeys(3);
    std::string  sz_Log          = readLog();
    const size_t siz_RecordBytes = (sz_Log.size() - DMS_TEST_HEADER.size()) / 3;
    sz_Log.erase(DMS_TEST_HEADER.size() + siz_RecordBytes, siz_RecordBytes);  // record 2
    writeLog(sz_Log);

    EXPECT_EQ(start(), -P_EINVARG);
    EXPECT_EQ(readLog(), sz_Log);
}

TEST_F(DmsManagerTest, ShortHeaderStartsFresh) {
    for (size_t i = 0; i < DMS_TEST_HEADER.size(); i++) {
        writeLog(DMS_TEST_HEADER.substr(0, i));
        ASSERT_EQ(start(), P_OK) << i << " bytes";
        EXPECT_TRUE(dms_vec_recovered.empty());
        DMS_Deinit();
        EXPECT_EQ(readLog(), DMS_TEST_HEADER) << i << " bytes";
    }
}

TEST_F(DmsManagerTest, WrongHeaderFailsAndKeepsTheFile) {
    const std::string sz_NewerVersion("PWAL\x02\x00\x00\x00", 8);
    for (const std::string& sz_Contents : {std::string("someone else's file"), sz_NewerVersion}) {
        writeLog(sz_Contents);
        EXPECT_EQ(start(), -P_EINVARG);
        EXPECT_EQ(readLog(), sz_Contents);
    }
}

TEST_F(DmsManagerTest, HandlerFailureStopsRecovery) {
    saveKeys(1);
    EXPECT_EQ(DMS_Init(m_str_config, dms_refuseRecord), -P_ENOMEM);

    ASSERT_EQ(start(), P_OK);  // the log was closed and is unharmed
    EXPECT_EQ(dms_vec_recovered.size(), 1U);
}

// ---- Saving -------------------------------------------------------------------------------------

TEST_F(DmsManagerTest, EverySyncModeReportsSavedChanges) {
    uint64_t u64_Expected = 0;
    for (const DMS_SyncMode enm_Mode :
         {DMS_SyncMode::SYNC_ALWAYS, DMS_SyncMode::SYNC_EVERYSEC, DMS_SyncMode::SYNC_NO}) {
        m_str_config.enm_SyncMode = enm_Mode;
        dms_int_savedCalls        = 0;
        ASSERT_EQ(start(), P_OK);
        ASSERT_EQ(DMS_Run(dms_countSaved), P_OK);

        uint64_t u64_Sequence = 0;
        ASSERT_EQ(DMS_Append(WAL_RecordType::REC_SET, {"k", "v"}, &u64_Sequence), P_OK);
        EXPECT_EQ(u64_Sequence, ++u64_Expected);
        EXPECT_TRUE(dms_waitFor([] { return dms_int_savedCalls > 0; }));
        EXPECT_EQ(DMS_GetSavedSequence(), u64_Expected);
        DMS_Deinit();
    }
}

TEST_F(DmsManagerTest, SeveralThreadsLoseNothing) {
    constexpr int INT_THREADS = 4;
    constexpr int INT_CHANGES = 500;

    ASSERT_EQ(start(), P_OK);
    ASSERT_EQ(DMS_Run(dms_countSaved), P_OK);

    std::atomic<int>         int_Failures{0};
    std::vector<std::thread> vec_Threads;
    for (int i = 0; i < INT_THREADS; i++) {
        vec_Threads.emplace_back([i, &int_Failures] {
            for (int j = 0; j < INT_CHANGES; j++) {
                uint64_t u64_Sequence = 0;
                if (DMS_Append(WAL_RecordType::REC_SET, {std::to_string(i), std::to_string(j)},
                               &u64_Sequence) != P_OK) {
                    int_Failures++;
                }
            }
        });
    }
    for (std::thread& thr_Writer : vec_Threads) {
        thr_Writer.join();
    }
    EXPECT_EQ(int_Failures, 0);
    DMS_Deinit();

    /* Every change is there, and each thread's changes are in the order it made them */
    ASSERT_EQ(start(), P_OK);
    ASSERT_EQ(dms_vec_recovered.size(), static_cast<size_t>(INT_THREADS * INT_CHANGES));
    std::vector<int> vec_Next(INT_THREADS, 0);
    for (const WAL_Record& str_Record : dms_vec_recovered) {
        int& int_Next = vec_Next[std::stoul(str_Record.vec_Args[0])];
        ASSERT_EQ(str_Record.vec_Args[1], std::to_string(int_Next));
        int_Next++;
    }
}

TEST_F(DmsManagerTest, TooLargeChangeIsRefusedAndSkipsNoNumber) {
    uint64_t u64_Sequence = 0;
    ASSERT_EQ(start(), P_OK);

    const std::string sz_TooLarge(middlewares::WAL_MAX_PAYLOAD_SIZE, 'x');
    EXPECT_EQ(DMS_Append(WAL_RecordType::REC_SET, {"k", sz_TooLarge}, &u64_Sequence), -P_ERANGE);
    EXPECT_EQ(u64_Sequence, 0U);

    /* Would hang here if the failure above had kept the lock */
    EXPECT_EQ(DMS_Append(WAL_RecordType::REC_SET, {"k", "v"}, &u64_Sequence), P_OK);
    EXPECT_EQ(u64_Sequence, 1U);
}

TEST_F(DmsManagerTest, NotReadyWhenTooMuchIsWaiting) {
    /* No DMS_Run(), so nothing leaves the queue. Its limit is 64 MiB */
    ASSERT_EQ(start(), P_OK);
    const std::string sz_Value(1000 * 1000, 'x');
    int               int_Appended = 0;
    while (DMS_CheckReady() == P_OK && int_Appended < 100) {
        uint64_t u64_Sequence = 0;
        ASSERT_EQ(DMS_Append(WAL_RecordType::REC_SET, {"k", sz_Value}, &u64_Sequence), P_OK);
        int_Appended++;
    }
    EXPECT_EQ(DMS_CheckReady(), -P_ENOMEM);
    EXPECT_EQ(int_Appended, 68);  // the first count of 1 MB records that reaches 64 MiB
}

TEST_F(DmsManagerTest, FailedWriteIsFinal) {
    ASSERT_EQ(start(), P_OK);
    ASSERT_EQ(DMS_Run(dms_countSaved), P_OK);

    /* A file size limit makes write() fail, like a full disk. By default it also sends SIGXFSZ,
       which would end the test */
    rlimit str_Before{};
    ASSERT_EQ(getrlimit(RLIMIT_FSIZE, &str_Before), 0);
    rlimit str_Limit          = str_Before;
    str_Limit.rlim_cur        = DMS_TEST_HEADER.size();
    const auto ptr_OldHandler = std::signal(SIGXFSZ, SIG_IGN);
    ASSERT_EQ(setrlimit(RLIMIT_FSIZE, &str_Limit), 0);

    uint64_t   u64_Sequence = 0;
    const int  int_Ret      = DMS_Append(WAL_RecordType::REC_SET, {"k", "v"}, &u64_Sequence);
    const bool bol_Told     = dms_waitFor([] { return dms_int_savedCalls > 0; });

    setrlimit(RLIMIT_FSIZE, &str_Before);
    std::signal(SIGXFSZ, ptr_OldHandler);

    ASSERT_EQ(int_Ret, P_OK);  // queued; the failure comes later
    ASSERT_TRUE(bol_Told);

    /* Writing would work again now, but DMS must not go on */
    EXPECT_LT(DMS_GetStatus(), 0);
    EXPECT_EQ(DMS_CheckReady(), DMS_GetStatus());
    EXPECT_EQ(DMS_Append(WAL_RecordType::REC_SET, {"k", "v"}, &u64_Sequence), DMS_GetStatus());
    EXPECT_EQ(DMS_GetSavedSequence(), 0U);
    DMS_Deinit();
    EXPECT_LT(DMS_GetStatus(), 0);  // still there for main's exit code

    ASSERT_EQ(start(), P_OK);
    EXPECT_TRUE(dms_vec_recovered.empty());
}

}  // namespace
}  // namespace pumpkin::services
