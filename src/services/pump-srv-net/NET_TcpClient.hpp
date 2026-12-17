/**
 ******************************************************************************
 * @file    NET_TcpClient.hpp
 * @author  Shangjie Zheng
 * @brief   Blocking TCP client (the user end of a connection): public interface.
 *          This file declares:
 *           + NetClientConfig: the server to connect to, and the timeout
 *           + TcpClient: connects, sends whole messages, and collects the
 *             server's bytes; what the bytes mean is up to the caller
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
#ifndef PUMPKIN_NET_TCPCLIENT_HPP_
#define PUMPKIN_NET_TCPCLIENT_HPP_

#include <cstddef>
#include <cstdint>
#include <string>

#include "services/pump-srv-net/NET_ServerConfig.hpp"
#include "services/pump-srv-net/NET_TcpSocket.hpp"
#include "services/pump-srv-net/NET_Transport.hpp"

namespace pumpkin::services {

inline constexpr uint32_t NET_CLIENT_TIMEOUT_MS      = 2000;         // default wait limit
inline constexpr size_t   NET_CLIENT_MAX_READ_BUFFER = 1024 * 1024;  // 1 MB

struct NetClientConfig {
    std::string sz_ServerIp   = NET_DEFAULT_BIND_IP;
    uint16_t    u16_Port      = NET_DEFAULT_PORT;
    uint32_t    u32_TimeoutMs = NET_CLIENT_TIMEOUT_MS;
};

class TcpClient : public NetTransport {
public:
    /**
     * @brief Construct a client. Nothing is opened until connect() is called.
     *
     * @param str_Config The server to connect to, and how long each wait may take.
     */
    explicit TcpClient(const NetClientConfig& str_Config);

    /**
     * @brief Closes the connection, if open.
     */
    ~TcpClient() override = default;

    TcpClient(const TcpClient&)            = delete;
    TcpClient& operator=(const TcpClient&) = delete;

    /**
     * @brief Connects to the server. Empties the read buffer first. If it fails, nothing is left
     *        open, so connect() can be retried.
     *
     * @return P_OK; -P_EALREADY if already connected; -P_EINVARG for a bad IP address;
     *         -P_ETIMEDOUT if the server didn't answer in time; another negative P_E* code if
     *         connecting failed (e.g. nobody listening).
     */
    int connect() override;

    /**
     * @brief Sends all of the bytes, waiting for room in the socket when needed.
     *
     * @param sz_Data The bytes to send.
     *
     * @return P_OK once every byte is sent; -P_ENOTINIT if not connected; -P_ETIMEDOUT if the
     *         socket had no room for longer than the timeout; another negative P_E* code if
     *         send() failed. On failure some bytes may already be sent: close() the client.
     */
    int send(const std::string& sz_Data) override;

    /**
     * @brief Waits for new bytes from the server and adds them to the read buffer. Check the
     *        buffer with receive() first: read() waits even if a full reply is already there.
     *
     * @return P_OK if bytes were added; -P_ENOTINIT if not connected; -P_ETIMEDOUT if nothing
     *         arrived in time; -P_ERANGE if the read buffer holds NET_CLIENT_MAX_READ_BUFFER bytes
     *         (use some first); -P_ECLOSED if the server closed the connection (the client is now
     *         closed, but the bytes already received stay in the buffer); another negative P_E*
     *         code if recv() failed.
     */
    int read() override;

    /**
     * @brief Gives the bytes received that nobody has used yet. The caller removes what it uses
     *        (e.g. one complete reply) and leaves the rest. Doesn't wait, and works after
     *        -P_ECLOSED too.
     *
     * @param ptr_InBuff Receives a pointer to those bytes. Valid while the client exists.
     *
     * @return P_OK; -P_EINVARG for a NULL pointer.
     */
    int receive(std::string** ptr_InBuff) override;

    /**
     * @brief Closes the connection and drops unused bytes. Harmless if not connected.
     */
    void close() override;

    /**
     * @brief Tells whether the client is connected.
     *
     * @return true after a successful connect(), until close() or -P_ECLOSED.
     */
    bool isConnected() const override;

private:
    int openConnection();

    TcpSocket   m_obj_socket;
    std::string m_sz_readBuffer;
    std::string m_sz_serverIp;
    uint16_t    m_u16_port;
    uint32_t    m_u32_timeoutMs;
};

}  // namespace pumpkin::services

#endif  // PUMPKIN_NET_TCPCLIENT_HPP_
