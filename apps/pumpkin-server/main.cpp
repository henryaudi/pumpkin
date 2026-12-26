/**
 ******************************************************************************
 * @file    main.cpp
 * @author  Shangjie Zheng
 * @brief   Entry point of the pumpkin-server executable.
 *          This file provides:
 *           + main(): initializes each module, serves clients until Ctrl+C or
 *             `kill`, then shuts the modules down in reverse order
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

#include <unistd.h>

#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>

#include "applications/pump-app-eng/ENG_KvStore.hpp"
#include "applications/pump-app-pdo/PDO_Orchestrator.hpp"
#include "common/log/logger.hpp"
#include "common/stat/status.hpp"
#include "pumpkin-common/APP_Banner.hpp"
#include "services/pump-srv-cms/CMS_Manager.hpp"
#include "services/pump-srv-dms/DMS_Manager.hpp"
#include "services/pump-srv-net/NET_TcpServer.hpp"

LOG_MODULE_REGISTER(SRV, LOG_LEVEL_INF)

namespace {

/**
 * @brief Called by the OS on Ctrl+C (SIGINT) or `kill` (SIGTERM): asks the server to stop.
 *
 * @details A signal handler may only do async-signal-safe work; NET_StopServer() only sets an
 *          atomic flag, and NET_RunServer() returns within NET_POLL_TIMEOUT_MS.
 *
 * @param int_Signal The signal number (unused).
 */
void srv_handleStopSignal([[maybe_unused]] int int_Signal) {
    pumpkin::services::NET_StopServer();
}

/**
 * @brief Prints the banner and the server's address, PID and how to stop it.
 *        Only called when stdout is a terminal.
 */
void srv_printStartupInfo() {
    const bool  bol_Color = pumpkin::apps::APP_UseColor(STDOUT_FILENO);
    const char* sz_Reset  = pumpkin::apps::APP_Color(bol_Color, pumpkin::apps::APP_COLOR_RESET);
    const char* sz_Orange = pumpkin::apps::APP_Color(bol_Color, pumpkin::apps::APP_COLOR_ORANGE);
    const char* sz_Dim    = pumpkin::apps::APP_Color(bol_Color, pumpkin::apps::APP_COLOR_DIM);

    const pumpkin::services::NetServerConfig& str_NetConfig =
        pumpkin::services::NET_GetServerConfig();

    pumpkin::apps::APP_PrintBanner(bol_Color);
    std::printf("  %sPumpkin Server v%s%s\n", sz_Orange, PUMPKIN_VERSION, sz_Reset);
    std::printf("  Address %s:%u\n", str_NetConfig.sz_BindIp.c_str(),
                static_cast<unsigned int>(str_NetConfig.u16_Port));
    std::printf("  PID     %d\n", static_cast<int>(getpid()));
    std::printf("  %sStop with Ctrl+C%s\n\n", sz_Dim, sz_Reset);
    std::fflush(stdout);
}

void srv_shutdown() {
    pumpkin::services::DMS_Deinit();
    pumpkin::services::NET_DeinitServer();
    pumpkin::applications::PDO_Deinit();
}
}  // namespace

int main(int argc, char* argv[]) {
    pumpkin::applications::KvStore obj_Store;

    LOG_Init("info");

    if (pumpkin::services::CMS_Init(argc, argv) < 0) {
        return EXIT_FAILURE;
    }
    if (isatty(STDOUT_FILENO) == 1) {
        srv_printStartupInfo();
    }
    if (pumpkin::applications::PDO_Init(&obj_Store) < 0) {
        return EXIT_FAILURE;
    }
    if (pumpkin::services::DMS_Init(pumpkin::services::DMS_GetConfig(),
                                    pumpkin::applications::PDO_OnRecover) < 0) {
        srv_shutdown();
        return EXIT_FAILURE;
    }
    if (pumpkin::services::NET_Init(pumpkin::services::NET_GetServerConfig(),
                                    pumpkin::applications::PDO_OnReceive) < 0) {
        srv_shutdown();
        return EXIT_FAILURE;
    }
    if (pumpkin::services::DMS_Run(pumpkin::applications::PDO_OnSaved) < 0) {
        srv_shutdown();
        return EXIT_FAILURE;
    }

    std::signal(SIGINT, srv_handleStopSignal);   // Register signal handler for Ctrl+C
    std::signal(SIGTERM, srv_handleStopSignal);  // Register signal handler for `kill` command

    const int int_Ret = pumpkin::services::NET_RunServer();

    /* Shutdown sequence: reverse order of initialization */
    LOG_INF("shutting down");
    srv_shutdown();

    const bool bol_IsAllSaved = pumpkin::services::DMS_GetStatus() == P_OK;
    return (int_Ret == P_OK && bol_IsAllSaved) ? EXIT_SUCCESS : EXIT_FAILURE;
}
