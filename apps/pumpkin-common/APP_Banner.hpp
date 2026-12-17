/**
 ******************************************************************************
 * @file    APP_Banner.hpp
 * @author  Shangjie Zheng
 * @brief   Startup banner and ANSI colour helpers shared by the Pumpkin programs.
 *          This file provides:
 *           + APP_UseColor(): whether a stream should get colour
 *           + APP_Color(): a colour code, or "" when colour is off
 *           + APP_PrintBanner(): the pumpkin art, wordmark and tagline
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

#ifndef PUMPKIN_APP_BANNER_HPP_
#define PUMPKIN_APP_BANNER_HPP_

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pumpkin::apps {

/* ANSI colour codes */
inline constexpr const char APP_COLOR_RESET[]  = "\033[0m";
inline constexpr const char APP_COLOR_BOLD[]   = "\033[1m";
inline constexpr const char APP_COLOR_DIM[]    = "\033[2m";
inline constexpr const char APP_COLOR_RED[]    = "\033[31m";
inline constexpr const char APP_COLOR_CYAN[]   = "\033[36m";
inline constexpr const char APP_COLOR_GREEN[]  = "\033[38;5;70m";
inline constexpr const char APP_COLOR_ORANGE[] = "\033[38;5;208m";

/* Stem and leaf (printed green) */
inline constexpr const char APP_ART_STEM[] = R"ART(                                 ____
                               _/   /  ______
                              /   _/ _/     /
                             |   | _/______/
)ART";

/* Pumpkin body (printed orange) */
inline constexpr const char APP_ART_BODY[] = R"ART(                     ____    |___|   ____
                   _/     _  ____  _     \_
                 _/     _/ _/    \_ \_     \_
               _/     _/ _/        \_ \_     \_
              |      |  |            |  |      |
              |      |  |            |  |      |
              |      |  |            |  |      |
              |      |  |            |  |      |
              |      |  |            |  |      |
               \_    |  \_          _/  |    _/
                 \_   \_  \_      _/  _/   _/
                   \____\   \____/   /____/
)ART";

/* "Pumpkin" lettering (printed bold orange) */
inline constexpr const char APP_ART_WORDMARK[] =
    R"ART( _______                                  __      __
|  ___  \                                |  |    |__|
| |___| |  __   __   _________   ______  |  | __  __   ______
|  ____/  |  | |  | |  _   _  \ |  __  \ |  |/ / |  | |  __  \
| |       |  |_|  | | | | | | | | |__| | |    <  |  | | |  | |
|_|        \_____/  |_| |_| |_| |   __/  |__|\_\ |__| |_|  |_|
                                |__|
)ART";

inline constexpr const char APP_TAGLINE[] = "              In-Memory Key-Value Database";

/**
 * @brief Decides whether output on a file descriptor should be coloured.
 *
 * @param int_Fd The file descriptor, e.g. STDOUT_FILENO.
 *
 * @return true if int_Fd is a terminal, NO_COLOR is unset and TERM is not "dumb".
 */
inline bool APP_UseColor(int int_Fd) {
    if (std::getenv("NO_COLOR") != nullptr) {
        return false;
    }

    /* Check terminal */
    const char* sz_Term = std::getenv("TERM");
    if (sz_Term != nullptr && std::strcmp(sz_Term, "dumb") == 0) {
        return false;  // Terminal is "dumb", no color
    }

    return isatty(int_Fd) == 1;
}

/**
 * @brief Returns a colour code, or an empty string when colour is off.
 *
 * @param bol_On  Whether colour is on.
 * @param sz_Code One of the APP_COLOR_* codes.
 *
 * @return sz_Code if bol_On, else "".
 */
inline const char* APP_Color(bool bol_On, const char* sz_Code) {
    return bol_On ? sz_Code : "";
}

/**
 * @brief Prints the pumpkin art, the wordmark and the tagline to stdout.
 *
 * @param bol_Color Whether to colour the output.
 */
inline void APP_PrintBanner(bool bol_Color) {
    const char* sz_Reset = APP_Color(bol_Color, APP_COLOR_RESET);

    std::printf("%s%s%s", APP_Color(bol_Color, APP_COLOR_GREEN), APP_ART_STEM, sz_Reset);
    std::printf("%s%s%s\n", APP_Color(bol_Color, APP_COLOR_ORANGE), APP_ART_BODY, sz_Reset);
    std::printf("%s%s%s%s\n", APP_Color(bol_Color, APP_COLOR_BOLD),
                APP_Color(bol_Color, APP_COLOR_ORANGE), APP_ART_WORDMARK, sz_Reset);
    std::printf("%s%s%s\n\n", APP_Color(bol_Color, APP_COLOR_DIM), APP_TAGLINE, sz_Reset);
}

}  // namespace pumpkin::apps

#endif  // PUMPKIN_APP_BANNER_HPP_
