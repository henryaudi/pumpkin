/**
 ******************************************************************************
 * @file    byteorder.hpp
 * @author  Shangjie Zheng
 * @brief   Byte order helpers (header-only).
 *          This file provides functions to:
 *           + Write an integer as little-endian bytes
 *           + Read an integer from little-endian bytes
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

#ifndef PUMPKIN_BYTES_BYTEORDER_HPP_
#define PUMPKIN_BYTES_BYTEORDER_HPP_

#include <cstdint>

// ---- Write -------------------------------------------------------------------------------------

inline void BYTES_PutLe16(uint8_t* ptr_Dst, uint16_t u16_Value) {
    ptr_Dst[0] = static_cast<uint8_t>(u16_Value & 0xFF);
    ptr_Dst[1] = static_cast<uint8_t>(u16_Value >> 8);
}

inline void BYTES_PutLe32(uint8_t* ptr_Dst, uint32_t u32_Value) {
    BYTES_PutLe16(ptr_Dst, static_cast<uint16_t>(u32_Value & 0xFFFF));
    BYTES_PutLe16(ptr_Dst + 2, static_cast<uint16_t>(u32_Value >> 16));
}

inline void BYTES_PutLe64(uint8_t* ptr_Dst, uint64_t u64_Value) {
    BYTES_PutLe32(ptr_Dst, static_cast<uint32_t>(u64_Value & 0xFFFFFFFF));
    BYTES_PutLe32(ptr_Dst + 4, static_cast<uint32_t>(u64_Value >> 32));
}

// ---- Read --------------------------------------------------------------------------------------

inline uint16_t BYTES_GetLe16(const uint8_t* ptr_Src) {
    return static_cast<uint16_t>(ptr_Src[0] | (ptr_Src[1] << 8));
}

inline uint32_t BYTES_GetLe32(const uint8_t* ptr_Src) {
    return static_cast<uint32_t>(BYTES_GetLe16(ptr_Src)) |
           (static_cast<uint32_t>(BYTES_GetLe16(ptr_Src + 2)) << 16);
}

inline uint64_t BYTES_GetLe64(const uint8_t* ptr_Src) {
    return static_cast<uint64_t>(BYTES_GetLe32(ptr_Src)) |
           (static_cast<uint64_t>(BYTES_GetLe32(ptr_Src + 4)) << 32);
}

#endif  // PUMPKIN_BYTES_BYTEORDER_HPP_
