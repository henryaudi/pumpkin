/**
 ******************************************************************************
 * @file    byteorderTest.cpp
 * @author  Shangjie Zheng
 * @brief   Unit tests for the byte order helpers.
 *          This file tests:
 *           + The exact bytes written for each size
 *           + Reading the same bytes back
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

#include "common/bytes/byteorder.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

namespace {

TEST(ByteOrder, Le16IsLowByteFirst) {
    std::array<uint8_t, 2>       arr_Buf{};
    const std::array<uint8_t, 2> arr_Expected = {0xEF, 0xBE};

    BYTES_PutLe16(arr_Buf.data(), 0xBEEF);
    EXPECT_EQ(arr_Buf, arr_Expected);
    EXPECT_EQ(BYTES_GetLe16(arr_Buf.data()), 0xBEEF);
}

TEST(ByteOrder, Le32IsLowByteFirst) {
    std::array<uint8_t, 4>       arr_Buf{};
    const std::array<uint8_t, 4> arr_Expected = {0xEF, 0xBE, 0xAD, 0xDE};

    BYTES_PutLe32(arr_Buf.data(), 0xDEADBEEF);
    EXPECT_EQ(arr_Buf, arr_Expected);
    EXPECT_EQ(BYTES_GetLe32(arr_Buf.data()), 0xDEADBEEFU);
}

TEST(ByteOrder, Le64IsLowByteFirst) {
    std::array<uint8_t, 8>       arr_Buf{};
    const std::array<uint8_t, 8> arr_Expected = {0xF8, 0xF7, 0xF6, 0xF5, 0xF4, 0xF3, 0xF2, 0xF1};

    BYTES_PutLe64(arr_Buf.data(), 0xF1F2F3F4F5F6F7F8ULL);
    EXPECT_EQ(arr_Buf, arr_Expected);
    EXPECT_EQ(BYTES_GetLe64(arr_Buf.data()), 0xF1F2F3F4F5F6F7F8ULL);
}

}  // namespace
