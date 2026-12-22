/**
 ******************************************************************************
 * @file    WAL_CodecTest.cpp
 * @author  Shangjie Zheng
 * @brief   Unit tests for the Write-Ahead Log (WAL) record format.
 *          This file tests:
 *           + WAL_Crc32c against the standard check value
 *           + WAL_EncodeRecord against the exact bytes of a record
 *           + WAL_DecodeRecord: round trips, several records, cut-off and damaged records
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

#include "middlewares/pump-mid-wal/WAL_Codec.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "common/bytes/byteorder.hpp"
#include "common/stat/status.hpp"

namespace pumpkin::middlewares {
namespace {

/* SET a 1 with sequence 7. The checksum (bytes 0-3) is checked separately */
constexpr std::array<uint8_t, 27> WAL_TEST_RECORD = {
    0x00, 0x00, 0x00, 0x00,                          // checksum, filled in by the encoder
    0x0B, 0x00, 0x00, 0x00,                          // payload length 11
    0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  // sequence 7
    0x01,                                            // REC_SET
    0x01, 0x00, 0x00, 0x00, 'a',                     // arg 1
    0x01, 0x00, 0x00, 0x00, '1',                     // arg 2
};

/* Recalculates the checksum after a test edits a record on purpose */
void wal_resealRecord(std::vector<uint8_t>* ptr_Record) {
    const uint32_t u32_Crc =
        WAL_Crc32c(ptr_Record->data() + WAL_OFFSET_LENGTH, ptr_Record->size() - WAL_OFFSET_LENGTH);
    BYTES_PutLe32(ptr_Record->data() + WAL_OFFSET_CHECKSUM, u32_Crc);
}

// ---- Checksum -----------------------------------------------------------------------------------

TEST(WalCrc32c, MatchesStandardCheckValue) {
    const std::string          sz_Text = "123456789";
    const std::vector<uint8_t> vec_Bytes(sz_Text.begin(), sz_Text.end());

    EXPECT_EQ(WAL_Crc32c(vec_Bytes.data(), vec_Bytes.size()), 0xE3069283U);
}

TEST(WalCrc32c, EmptyInputIsZero) {
    EXPECT_EQ(WAL_Crc32c(nullptr, 0), 0x00000000U);
}

// ---- Encoding -----------------------------------------------------------------------------------

TEST(WalEncode, WritesTheExactLayout) {
    std::vector<uint8_t> vec_Buffer;
    ASSERT_EQ(WAL_EncodeRecord(7, WAL_RecordType::REC_SET, {"a", "1"}, &vec_Buffer), P_OK);
    ASSERT_EQ(vec_Buffer.size(), WAL_TEST_RECORD.size());

    for (size_t i = WAL_OFFSET_LENGTH; i < WAL_TEST_RECORD.size(); i++) {
        EXPECT_EQ(vec_Buffer[i], WAL_TEST_RECORD[i]) << "byte " << i;
    }

    const uint32_t u32_Expected =
        WAL_Crc32c(vec_Buffer.data() + WAL_OFFSET_LENGTH, vec_Buffer.size() - WAL_OFFSET_LENGTH);
    EXPECT_EQ(BYTES_GetLe32(vec_Buffer.data() + WAL_OFFSET_CHECKSUM), u32_Expected);
}

TEST(WalEncode, AppendsWithoutTouchingExistingBytes) {
    std::vector<uint8_t> vec_Buffer = {0xAA, 0xBB};
    ASSERT_EQ(WAL_EncodeRecord(7, WAL_RecordType::REC_SET, {"a", "1"}, &vec_Buffer), P_OK);

    ASSERT_EQ(vec_Buffer.size(), 2 + WAL_TEST_RECORD.size());
    EXPECT_EQ(vec_Buffer[0], 0xAA);
    EXPECT_EQ(vec_Buffer[1], 0xBB);

    WAL_Record str_Record;
    EXPECT_EQ(WAL_DecodeRecord(vec_Buffer.data() + 2, vec_Buffer.size() - 2, &str_Record),
              static_cast<int>(WAL_TEST_RECORD.size()));
}

TEST(WalEncode, PayloadAtTheLimitIsAccepted) {
    /* type + one length field + data = exactly WAL_MAX_PAYLOAD_SIZE */
    const std::string sz_Big(WAL_MAX_PAYLOAD_SIZE - WAL_TYPE_SIZE - WAL_ARG_LENGTH_SIZE, 'x');

    std::vector<uint8_t> vec_Buffer;
    ASSERT_EQ(WAL_EncodeRecord(1, WAL_RecordType::REC_DEL, {sz_Big}, &vec_Buffer), P_OK);
    EXPECT_EQ(vec_Buffer.size(), WAL_HEADER_SIZE + WAL_MAX_PAYLOAD_SIZE);

    WAL_Record str_Record;
    ASSERT_GT(WAL_DecodeRecord(vec_Buffer.data(), vec_Buffer.size(), &str_Record), 0);
    ASSERT_EQ(str_Record.vec_Args.size(), 1u);
    EXPECT_EQ(str_Record.vec_Args[0], sz_Big);
}

TEST(WalEncode, RejectsBadInputAndAddsNothing) {
    const std::string sz_TooBig(WAL_MAX_PAYLOAD_SIZE, 'x');

    std::vector<uint8_t> vec_Buffer = {0xAA};
    EXPECT_EQ(WAL_EncodeRecord(1, WAL_RecordType::REC_SET, {"k", sz_TooBig}, &vec_Buffer),
              -P_ERANGE);
    EXPECT_EQ(vec_Buffer.size(), 1u);

    EXPECT_EQ(WAL_EncodeRecord(1, WAL_RecordType::REC_SET, {"a", "1"}, nullptr), -P_EINVARG);
}

// ---- Decoding -----------------------------------------------------------------------------------

TEST(WalDecode, RoundTripKeepsEveryField) {
    /* Several pairs, an empty value, and bytes a text protocol would choke on */
    const std::vector<std::string> vec_Args = {
        "name", "pumpkin", "empty", "", std::string("a\0b\r\n", 5), "v"};

    std::vector<uint8_t> vec_Buffer;
    ASSERT_EQ(
        WAL_EncodeRecord(0xF1F2F3F4F5F6F7F8ULL, WAL_RecordType::REC_SET, vec_Args, &vec_Buffer),
        P_OK);

    WAL_Record str_Record;
    EXPECT_EQ(WAL_DecodeRecord(vec_Buffer.data(), vec_Buffer.size(), &str_Record),
              static_cast<int>(vec_Buffer.size()));
    EXPECT_EQ(str_Record.u64_Sequence, 0xF1F2F3F4F5F6F7F8ULL);
    EXPECT_EQ(str_Record.enm_Type, WAL_RecordType::REC_SET);
    EXPECT_EQ(str_Record.vec_Args, vec_Args);
}

TEST(WalDecode, RecordWithNoArgumentsRoundTrips) {
    std::vector<uint8_t> vec_Buffer;
    ASSERT_EQ(WAL_EncodeRecord(3, WAL_RecordType::REC_DEL, {}, &vec_Buffer), P_OK);
    EXPECT_EQ(vec_Buffer.size(), WAL_HEADER_SIZE + WAL_TYPE_SIZE);

    WAL_Record str_Record;
    EXPECT_EQ(WAL_DecodeRecord(vec_Buffer.data(), vec_Buffer.size(), &str_Record),
              static_cast<int>(vec_Buffer.size()));
    EXPECT_EQ(str_Record.enm_Type, WAL_RecordType::REC_DEL);
    EXPECT_TRUE(str_Record.vec_Args.empty());
}

TEST(WalDecode, ReadsRecordsOneAfterAnother) {
    std::vector<uint8_t> vec_Buffer;
    ASSERT_EQ(WAL_EncodeRecord(1, WAL_RecordType::REC_SET, {"a", "1"}, &vec_Buffer), P_OK);
    ASSERT_EQ(WAL_EncodeRecord(2, WAL_RecordType::REC_DEL, {"a"}, &vec_Buffer), P_OK);
    ASSERT_EQ(WAL_EncodeRecord(3, WAL_RecordType::REC_SET, {"b", "2", "c", "3"}, &vec_Buffer),
              P_OK);

    const std::array<WAL_RecordType, 3> arr_Types = {
        WAL_RecordType::REC_SET, WAL_RecordType::REC_DEL, WAL_RecordType::REC_SET};
    const std::array<size_t, 3> arr_ArgCounts = {2, 1, 4};

    size_t siz_Offset = 0;
    for (size_t i = 0; i < 3; i++) {
        WAL_Record str_Record;
        const int  int_Size = WAL_DecodeRecord(vec_Buffer.data() + siz_Offset,
                                               vec_Buffer.size() - siz_Offset, &str_Record);
        ASSERT_GT(int_Size, 0) << "record " << i;
        EXPECT_EQ(str_Record.u64_Sequence, i + 1);
        EXPECT_EQ(str_Record.enm_Type, arr_Types[i]);
        EXPECT_EQ(str_Record.vec_Args.size(), arr_ArgCounts[i]);
        siz_Offset += static_cast<size_t>(int_Size);
    }
    EXPECT_EQ(siz_Offset, vec_Buffer.size());
}

TEST(WalDecode, CutOffRecordNeedsMoreBytes) {
    std::vector<uint8_t> vec_Buffer;
    ASSERT_EQ(WAL_EncodeRecord(7, WAL_RecordType::REC_SET, {"key", "value"}, &vec_Buffer), P_OK);

    /* What a crash in the middle of a write leaves behind: every length short of the full record */
    WAL_Record str_Record;
    for (size_t i = 0; i < vec_Buffer.size(); i++) {
        EXPECT_EQ(WAL_DecodeRecord(vec_Buffer.data(), i, &str_Record), 0) << "length " << i;
    }
}

TEST(WalDecode, AnyFlippedBitIsRejected) {
    std::vector<uint8_t> vec_Buffer;
    ASSERT_EQ(WAL_EncodeRecord(7, WAL_RecordType::REC_SET, {"key", "value"}, &vec_Buffer), P_OK);

    WAL_Record str_Record;
    for (size_t i = 0; i < vec_Buffer.size(); i++) {
        for (int int_Bit = 0; int_Bit < 8; int_Bit++) {
            std::vector<uint8_t> vec_Damaged = vec_Buffer;
            vec_Damaged[i] ^= static_cast<uint8_t>(1U << int_Bit);
            const int int_Result =
                WAL_DecodeRecord(vec_Damaged.data(), vec_Damaged.size(), &str_Record);

            if (i >= WAL_OFFSET_LENGTH && i < WAL_OFFSET_SEQUENCE) {
                /* A larger length makes it look cut off (0) instead; never accepted either way */
                EXPECT_LE(int_Result, 0) << "byte " << i << ", bit " << int_Bit;
            } else {
                EXPECT_EQ(int_Result, -P_EINVARG) << "byte " << i << ", bit " << int_Bit;
            }
        }
    }
}

TEST(WalDecode, BadPayloadLengthIsRejected) {
    std::vector<uint8_t> vec_Zero(WAL_TEST_RECORD.begin(), WAL_TEST_RECORD.end());
    BYTES_PutLe32(vec_Zero.data() + WAL_OFFSET_LENGTH, 0);  // no room for the type
    WAL_Record str_Record;
    EXPECT_EQ(WAL_DecodeRecord(vec_Zero.data(), vec_Zero.size(), &str_Record), -P_EINVARG);

    std::vector<uint8_t> vec_Huge(WAL_TEST_RECORD.begin(), WAL_TEST_RECORD.end());
    BYTES_PutLe32(vec_Huge.data() + WAL_OFFSET_LENGTH,
                  static_cast<uint32_t>(WAL_MAX_PAYLOAD_SIZE + 1));
    EXPECT_EQ(WAL_DecodeRecord(vec_Huge.data(), vec_Huge.size(), &str_Record), -P_EINVARG);
}

TEST(WalDecode, ArgumentsThatDoNotFitAreRejected) {
    /* The checksum is valid in both cases, so only the argument check can catch them */
    std::vector<uint8_t> vec_TooLong(WAL_TEST_RECORD.begin(), WAL_TEST_RECORD.end());
    BYTES_PutLe32(vec_TooLong.data() + WAL_HEADER_SIZE + WAL_TYPE_SIZE, 2);  // arg 1 claims 2 bytes
    vec_TooLong.pop_back();  // and the record now ends 1 byte early
    BYTES_PutLe32(vec_TooLong.data() + WAL_OFFSET_LENGTH, 10);
    wal_resealRecord(&vec_TooLong);
    WAL_Record str_Record;
    EXPECT_EQ(WAL_DecodeRecord(vec_TooLong.data(), vec_TooLong.size(), &str_Record), -P_EINVARG);

    std::vector<uint8_t> vec_Stub(WAL_TEST_RECORD.begin(), WAL_TEST_RECORD.end());
    vec_Stub.insert(vec_Stub.end(), {0x00, 0x00});  // 2 bytes: too short for a length field
    BYTES_PutLe32(vec_Stub.data() + WAL_OFFSET_LENGTH, 13);
    wal_resealRecord(&vec_Stub);
    EXPECT_EQ(WAL_DecodeRecord(vec_Stub.data(), vec_Stub.size(), &str_Record), -P_EINVARG);
}

TEST(WalDecode, NullPointersAreRejected) {
    WAL_Record str_Record;
    EXPECT_EQ(WAL_DecodeRecord(nullptr, WAL_TEST_RECORD.size(), &str_Record), -P_EINVARG);
    EXPECT_EQ(WAL_DecodeRecord(WAL_TEST_RECORD.data(), WAL_TEST_RECORD.size(), nullptr),
              -P_EINVARG);
}

}  // namespace
}  // namespace pumpkin::middlewares
