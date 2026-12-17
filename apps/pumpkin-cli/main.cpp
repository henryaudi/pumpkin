/**
 ******************************************************************************
 * @file    main.cpp
 * @author  Shangjie Zheng
 * @brief   Entry point of the pumpkin-cli executable.
 *          This file provides:
 *           + main(): reads the options, connects to one server, then runs the
 *             request given on the command line, or reads requests from the
 *             terminal until "quit" or Ctrl+D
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

#include <arpa/inet.h>
#include <netinet/in.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

#include "applications/pump-app-api/API_Connection.hpp"
#include "common/pump-cmn-log/LOG_Logger.hpp"
#include "common/pump-cmn-stat/STAT_Status.hpp"
#include "pumpkin-common/APP_Banner.hpp"
#include "services/pump-srv-pwp/PWP_Codec.hpp"

namespace {

constexpr uint32_t CLI_MAX_PORT_VALUE = 65535;

bool cli_bol_Color = false;

struct CliOptions {
    std::string sz_HostIp      = pumpkin::services::NET_DEFAULT_BIND_IP;
    uint16_t    u16_ClientPort = pumpkin::services::NET_DEFAULT_PORT;
    std::string sz_ReqBuff;
    bool        bol_ShowHelp = false;
};

/**
 * @brief   Print the usage information for the CLI program.
 *
 * @param   sz_Program  The name of the CLI program (typically argv[0]).
 */
void cli_printUsage(const char* sz_Program) {
    std::fprintf(stderr,
                 "usage: %s [options] [request]\n"
                 "  --host <ipv4>     server address (default 127.0.0.1)\n"
                 "  --port <1-65535>  server port (default 7379)\n"
                 "  --help            show this text\n"
                 "With a request (e.g. %s GET name) it runs that one request and exits;\n"
                 "without one it reads requests from the terminal until \"quit\" or Ctrl+D.\n",
                 sz_Program, sz_Program);
}

/**
 * @brief Reads a port number: digits only, 1 to 65535.
 *
 * @param sz_Text  The text to read.
 * @param ptr_Port Receives the port.
 *
 * @return P_OK; -P_EINVARG for an empty text, a non-digit or port 0; -P_ERANGE above 65535.
 */
int cli_parsePort(const char* sz_Text, uint16_t* ptr_Port) {
    if (sz_Text[0] == '\0') {
        return -P_EINVARG;
    }

    uint32_t u32_Port = 0;
    for (const char* ptr_Ch = sz_Text; *ptr_Ch != '\0'; ptr_Ch++) {
        if (*ptr_Ch < '0' || *ptr_Ch > '9') {
            return -P_EINVARG;
        }

        u32_Port = u32_Port * 10 + static_cast<uint32_t>(*ptr_Ch - '0');
        if (u32_Port > CLI_MAX_PORT_VALUE) {
            return -P_ERANGE;
        }
    }

    if (u32_Port == 0) {
        return -P_EINVARG;  // 0 is not a valid port
    }

    *ptr_Port = static_cast<uint16_t>(u32_Port);
    return P_OK;
}

/**
 * @brief Reads the options. The first word that isn't an option starts the request, and
 *        everything from there on is that request (e.g. `pumpkin-cli --port 8000 GET name`).
 *
 * @param argc        The argument count.
 * @param argv        The argument values.
 * @param ptr_Options Receives the parsed options.
 *
 * @return P_OK; -P_EINVARG for an unknown option, a missing or bad value (reason printed).
 */
int cli_parseArgs(int argc, char* argv[], CliOptions* ptr_Options) {
    int int_Idx = 1;

    while (int_Idx < argc && std::strncmp(argv[int_Idx], "--", 2) == 0) {
        const char* sz_Arg = argv[int_Idx];

        if (std::strcmp(sz_Arg, "--help") == 0) {
            ptr_Options->bol_ShowHelp = true;
            return P_OK;
        }
        if (std::strcmp(sz_Arg, "--host") != 0 && std::strcmp(sz_Arg, "--port") != 0) {
            std::fprintf(stderr, "unknown option '%s'\n", sz_Arg);
            return -P_EINVARG;
        }
        if (int_Idx + 1 >= argc) {
            std::fprintf(stderr, "%s needs a value\n", sz_Arg);
            return -P_EINVARG;
        }

        const char* sz_Value = argv[int_Idx + 1];
        if (std::strcmp(sz_Arg, "--host") == 0) {
            in_addr str_Address{};
            if (inet_pton(AF_INET, sz_Value, &str_Address) != 1) {
                std::fprintf(stderr, "--host: '%s' is not an IPv4 address\n", sz_Value);
                return -P_EINVARG;
            }
            ptr_Options->sz_HostIp = sz_Value;
        } else if (cli_parsePort(sz_Value, &ptr_Options->u16_ClientPort) < 0) {
            std::fprintf(stderr, "--port: '%s' is not a port (1-65535)\n", sz_Value);
            return -P_EINVARG;
        }

        int_Idx += 2;  // Move past the option and its value
    }

    /* Parse the Pumpkin request body */
    while (int_Idx < argc) {
        if (!ptr_Options->sz_ReqBuff.empty()) {
            ptr_Options->sz_ReqBuff += ' ';
        }
        ptr_Options->sz_ReqBuff += argv[int_Idx];
        int_Idx++;
    }

    return P_OK;
}

/**
 * @brief Prints a reply.
 *
 * @param str_Reply The PWP reply to print.
 */
void cli_printReply(const pumpkin::services::PwpReply& str_Reply) {
    using pumpkin::apps::APP_Color;
    const char* sz_Reset = APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_RESET);

    switch (str_Reply.enm_Type) {
        case pumpkin::services::PwpReplyType::RPL_OK:
            std::cout << APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_GREEN) << "OK"
                      << sz_Reset << "\n";
            break;
        case pumpkin::services::PwpReplyType::RPL_PONG:
            std::cout << APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_GREEN) << "PONG"
                      << sz_Reset << "\n";
            break;
        case pumpkin::services::PwpReplyType::RPL_VALUE:
            std::cout << '"' << str_Reply.sz_Payload << "\"\n";
            break;
        case pumpkin::services::PwpReplyType::RPL_NIL:
            std::cout << APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_DIM) << "(nil)"
                      << sz_Reset << "\n";
            break;
        case pumpkin::services::PwpReplyType::RPL_INTEGER:
            std::cout << APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_CYAN) << "(integer) "
                      << str_Reply.s64_Integer << sz_Reset << "\n";
            break;
        case pumpkin::services::PwpReplyType::RPL_ERROR:
            std::cout << APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_RED) << "(error) "
                      << str_Reply.sz_Payload << sz_Reset << "\n";
            break;
    }
}

/**
 * @brief Runs one typed line: parse it, (re)connect if needed, send it, print the reply.
 *
 * @param ptr_Client The API connection to use for sending the request.
 * @param sz_Line    The typed line to process.
 *
 * @return P_OK if the line got an answer: a reply, or a parse error printed locally. A negative
 *         P_E* code if connecting or the request itself failed (nothing printed yet).
 */
int cli_runLine(pumpkin::applications::ApiConnection* ptr_Client, const std::string& sz_Line) {
    const pumpkin::services::PWP_ParsedRequest str_Parsed =
        pumpkin::services::PWP_ParseLine(sz_Line);
    if (!str_Parsed.opt_Request.has_value()) {
        std::cout << pumpkin::apps::APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_RED)
                  << "(error) " << str_Parsed.sz_Error
                  << pumpkin::apps::APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_RESET)
                  << "\n";
        return P_OK;
    }

    if (!ptr_Client->isConnected()) {
        const int int_Ret = ptr_Client->connect();
        if (int_Ret < 0) {
            return int_Ret;
        }
    }

    pumpkin::services::PwpReply str_Reply;
    const int int_Ret = ptr_Client->execute(str_Parsed.opt_Request.value(), &str_Reply);
    if (int_Ret < 0) {
        return int_Ret;
    }

    cli_printReply(str_Reply);
    return P_OK;
}

/**
 * @brief Prints why a line failed, and whether the connection is gone.
 *
 * @param int_Ret       The return code indicating the failure reason.
 * @param bol_Connected Whether the client is still connected.
 * @param sz_Address    The address of the server we attempted to connect to.
 */
void cli_printFailure(int int_Ret, bool bol_Connected, const std::string& sz_Address) {
    std::cerr << pumpkin::apps::APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_RED) << "(error) "
              << STAT_ToString(-int_Ret);
    if (!bol_Connected) {
        std::cerr << " (not connected to " << sz_Address << ")";
    }
    std::cerr << pumpkin::apps::APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_RESET) << "\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    LOG_Init("error");

    CliOptions str_Options;
    if (cli_parseArgs(argc, argv, &str_Options) < 0) {
        cli_printUsage(argv[0]);
        return EXIT_FAILURE;
    }
    if (str_Options.bol_ShowHelp) {
        cli_printUsage(argv[0]);
        return EXIT_SUCCESS;
    }

    /* Turn the color on in the terminal */
    cli_bol_Color = pumpkin::apps::APP_UseColor(STDOUT_FILENO);

    pumpkin::services::NetClientConfig   str_Config{.sz_ServerIp = str_Options.sz_HostIp,
                                                    .u16_Port    = str_Options.u16_ClientPort};
    pumpkin::applications::ApiConnection obj_Client(str_Config);
    const std::string                    sz_Address =
        str_Options.sz_HostIp + ":" + std::to_string(str_Options.u16_ClientPort);
    int int_Ret = obj_Client.connect();

    if (!str_Options.sz_ReqBuff.empty()) {
        if (int_Ret < 0) {
            std::cerr << "Could not connect to Pumpkin at " << sz_Address << ": "
                      << STAT_ToString(-int_Ret) << "\n";
            return EXIT_FAILURE;
        }

        int_Ret = cli_runLine(&obj_Client, str_Options.sz_ReqBuff);
        if (int_Ret < 0) {
            cli_printFailure(int_Ret, obj_Client.isConnected(), sz_Address);
            return EXIT_FAILURE;
        }

        return EXIT_SUCCESS;
    }

    /* Pumpkin CLI interactive mode - pending user input */
    const bool bol_Interactive = (isatty(STDIN_FILENO) == 1) && (isatty(STDOUT_FILENO) == 1);
    // clang-format off
    const char* sz_Reset  = pumpkin::apps::APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_RESET);
    const char* sz_Orange = pumpkin::apps::APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_ORANGE);
    const char* sz_Green  = pumpkin::apps::APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_GREEN);
    const char* sz_Red    = pumpkin::apps::APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_RED);
    const char* sz_Dim    = pumpkin::apps::APP_Color(cli_bol_Color, pumpkin::apps::APP_COLOR_DIM);
    // clang-format on
    if (bol_Interactive) {
        pumpkin::apps::APP_PrintBanner(cli_bol_Color);
        std::printf("  %sPumpkin CLI v%s%s\n", sz_Orange, PUMPKIN_VERSION, sz_Reset);
        if (obj_Client.isConnected()) {
            std::printf("  %sConnected to %s%s\n", sz_Green, sz_Address.c_str(), sz_Reset);
        } else {
            std::printf("  %sNot connected to %s: %s (will retry on the next request)%s\n", sz_Red,
                        sz_Address.c_str(), STAT_ToString(-int_Ret), sz_Reset);
        }
        std::printf("  %sType a request, e.g. SET name pumpkin. 'quit' or Ctrl+D to exit.%s\n\n",
                    sz_Dim, sz_Reset);
        std::fflush(stdout);
    } else if (int_Ret < 0) {
        std::cerr << "Could not connect to Pumpkin at " << sz_Address << ": "
                  << STAT_ToString(-int_Ret) << " (will retry on the next request)\n";
    }

    std::string sz_Line;
    while (true) {
        if (bol_Interactive) {
            if (obj_Client.isConnected()) {
                std::cout << sz_Orange << sz_Address << "> " << sz_Reset << std::flush;
            } else {
                std::cout << sz_Red << "not connected> " << sz_Reset << std::flush;
            }
        }
        if (!std::getline(std::cin, sz_Line)) {
            break;  // Ctrl + D or end of piped input
        }
        if (sz_Line.find_first_not_of(pumpkin::services::PWP_WHITESPACE) == std::string::npos) {
            continue;  // blank line
        }
        if (sz_Line == "quit" || sz_Line == "exit") {
            break;
        }

        int_Ret = cli_runLine(&obj_Client, sz_Line);
        if (int_Ret < 0) {
            cli_printFailure(int_Ret, obj_Client.isConnected(), sz_Address);
        }
    }

    if (bol_Interactive) {
        std::cout << "\n";
    }

    return EXIT_SUCCESS;
}
