/**
 ******************************************************************************
 * @file    WAL_Codec.hpp
 * @author  Shangjie Zheng
 * @brief   Write-Ahead Log (WAL) record format: public interface.
 *          This file declares functions to:
 *           + Encode one change as a log record
 *           + Decode and check one log record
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

#ifndef PUMPKIN_WAL_CODEC_HPP_
#define PUMPKIN_WAL_CODEC_HPP_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pumpkin::middlewares {

/*
   WAL record layout. All multi-byte integers are little-endian.

   Header (16 bytes):
   +-------------------+-------------------+-------------------+
   | Bytes 0-3         | Bytes 4-7         | Bytes 8-15        |
   +-------------------+-------------------+-------------------+
   | CRC32C            | Payload length    | Sequence number   |
   | u32, covers byte 4| u32, bytes after  | u64, goes up by 1 |
   | to the record end | the header        | with each record  |
   +-------------------+-------------------+-------------------+

   Payload (starts at byte 16):
   +-------------+-----------------+------------+-----------------+------------+-----
   | Byte 0      | 4 bytes         | N bytes    | 4 bytes         | M bytes    | ...
   +-------------+-----------------+------------+-----------------+------------+-----
   | Record type | Arg 1 length: N | Arg 1 data | Arg 2 length: M | Arg 2 data | ...
   | u8          | u32             |            | u32             |            |
   +-------------+-----------------+------------+-----------------+------------+-----

   REC_SET has one or more key value pairs. REC_DEL has one key.
*/
inline constexpr size_t WAL_OFFSET_CHECKSUM  = 0;
inline constexpr size_t WAL_OFFSET_LENGTH    = 4;
inline constexpr size_t WAL_OFFSET_SEQUENCE  = 8;
inline constexpr size_t WAL_HEADER_SIZE      = 16;
inline constexpr size_t WAL_TYPE_SIZE        = 1;
inline constexpr size_t WAL_ARG_LENGTH_SIZE  = 4;
inline constexpr size_t WAL_MAX_PAYLOAD_SIZE = 1024 * 1024;

/**
 * @brief Kinds of change. Stored on disk: never renumber, only add.
 */
enum class WAL_RecordType : uint8_t {
    REC_SET = 0x01,  // key value [key value ...]
    REC_DEL = 0x02,  // key
};

struct WAL_Record {
    uint64_t                 u64_Sequence = 0;
    WAL_RecordType           enm_Type     = WAL_RecordType::REC_SET;
    std::vector<std::string> vec_Args;
};

/**
 * @brief Calculates the CRC32C checksum of the bytes.
 *
 * @param ptr_Src    The bytes.
 * @param siz_Length Number of bytes.
 *
 * @return The checksum.
 */
uint32_t WAL_Crc32c(const uint8_t* ptr_Src, size_t siz_Length);

/**
 * @brief Adds one encoded record to the end of a buffer.
 *
 * @param u64_Sequence The record's sequence number.
 * @param enm_Type     The kind of change.
 * @param vec_Args     The keys and values.
 * @param ptr_Buffer   The address of the buffer to add to.
 *
 * @return P_OK; -P_EINVARG for a NULL buffer; -P_ERANGE if the payload is over
 *         WAL_MAX_PAYLOAD_SIZE. Nothing is added on failure.
 */
int WAL_EncodeRecord(uint64_t u64_Sequence, WAL_RecordType enm_Type,
                     const std::vector<std::string>& vec_Args, std::vector<uint8_t>* ptr_Buffer);

/**
 * @brief Decodes the record at the start of some bytes.
 *
 * @param ptr_Src    The bytes; may hold a partial record, or several records.
 * @param siz_Length Number of bytes.
 * @param ptr_Record Receives the record.
 *
 * @return Record size in bytes (> 0); 0 if the record is incomplete; -P_EINVARG if it is damaged
 *         or a pointer is NULL.
 */
int WAL_DecodeRecord(const uint8_t* ptr_Src, size_t siz_Length, WAL_Record* ptr_Record);

}  // namespace pumpkin::middlewares

#endif  // PUMPKIN_WAL_CODEC_HPP_
