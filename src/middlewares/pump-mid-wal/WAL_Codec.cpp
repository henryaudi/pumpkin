/**
 ******************************************************************************
 * @file    WAL_Codec.cpp
 * @author  Shangjie Zheng
 * @brief   Write-Ahead Log (WAL) record format.
 *          This file provides functions to:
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

#include "middlewares/pump-mid-wal/WAL_Codec.hpp"

#include <cstring>

#include "common/bytes/byteorder.hpp"
#include "common/stat/status.hpp"
#include "middlewares/pump-mid-wal/WAL_Crc32cTable.hpp"

namespace pumpkin::middlewares {

// ================================================================================================
// GLOBAL SCOPE
// ================================================================================================
uint32_t WAL_Crc32c(const uint8_t* ptr_Src, size_t siz_Length) {
    uint32_t u32_Crc = 0xFFFFFFFF;
    for (size_t i = 0; i < siz_Length; i++) {
        u32_Crc = (u32_Crc >> 8) ^ WAL_CRC32C_TABLE[(u32_Crc ^ ptr_Src[i]) & 0xFF];
    }

    return u32_Crc ^ 0xFFFFFFFF;
}

int WAL_EncodeRecord(uint64_t u64_Sequence, WAL_RecordType enm_Type,
                     const std::vector<std::string>& vec_Args, std::vector<uint8_t>* ptr_Buffer) {
    if (ptr_Buffer == nullptr) {
        return -P_EINVARG;
    }

    size_t siz_PayloadLen = WAL_TYPE_SIZE;
    for (const std::string& sz_Arg : vec_Args) {
        siz_PayloadLen += WAL_ARG_LENGTH_SIZE + sz_Arg.size();
    }
    if (siz_PayloadLen > WAL_MAX_PAYLOAD_SIZE) {
        return -P_ERANGE;
    }

    const size_t siz_BuffPrevSize = ptr_Buffer->size();
    const size_t siz_RecordSize   = WAL_HEADER_SIZE + siz_PayloadLen;

    /* Adjust buffer size to accommodate the new record */
    ptr_Buffer->resize(siz_BuffPrevSize + siz_RecordSize);

    /* Load the record header */
    uint8_t* ptr_RecordHeader = ptr_Buffer->data() + siz_BuffPrevSize;
    BYTES_PutLe32(ptr_RecordHeader + WAL_OFFSET_LENGTH, static_cast<uint32_t>(siz_PayloadLen));
    BYTES_PutLe64(ptr_RecordHeader + WAL_OFFSET_SEQUENCE, u64_Sequence);

    /* Load the record payload */
    uint8_t* ptr_RecordPayload = ptr_RecordHeader + WAL_HEADER_SIZE;
    *ptr_RecordPayload         = static_cast<uint8_t>(enm_Type);
    ptr_RecordPayload += WAL_TYPE_SIZE;
    for (const std::string& sz_Arg : vec_Args) {
        BYTES_PutLe32(ptr_RecordPayload, static_cast<uint32_t>(sz_Arg.size()));
        ptr_RecordPayload += WAL_TYPE_SIZE;
        std::memcpy(ptr_RecordPayload, sz_Arg.data(), sz_Arg.size());
        ptr_RecordPayload += sz_Arg.size();
    }

    /* Compute and store the CRC32C checksum for the record */
    uint32_t u32_Crc =
        WAL_Crc32c(ptr_RecordHeader + WAL_OFFSET_LENGTH, siz_PayloadLen - WAL_OFFSET_LENGTH);
    BYTES_PutLe32(ptr_RecordHeader + WAL_OFFSET_CHECKSUM, u32_Crc);

    return P_OK;
}

}  // namespace pumpkin::middlewares
