/**
 ******************************************************************************
 * @file    NET_TcpClient.cpp
 * @author  Shangjie Zheng
 * @brief   Blocking TCP client (non-blocking socket + poll() with a timeout).
 *          This file provides functions to:
 *           + Connect to a server, giving up after the timeout
 *           + Send whole messages, waiting for room in the socket
 *           + Read the server's bytes into the client's read buffer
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

#include "services/pump-srv-net/NET_TcpClient.hpp"

#include <poll.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <csignal>

#include "common/pump-cmn-stat/STAT_Status.hpp"

namespace pumpkin::services {

namespace {
// ================================================================================================
// PRIVATE SCOPE
// ================================================================================================
constexpr size_t NET_CLIENT_READ_CHUNK_SIZE = 4096;  // 4 KB

int net_waitFor(int fd_Socket, short s16_Events, uint32_t u32_TimeoutMs) {
    const int int_TimeoutMs = static_cast<int>(std::min<uint32_t>(u32_TimeoutMs, INT_MAX));
    pollfd    str_PollFd{fd_Socket, s16_Events, 0};

    while (true) {
        const int int_Ready = poll(&str_PollFd, 1, int_TimeoutMs);
        if (int_Ready > 0) {
            return P_OK;
        }
        if (int_Ready == 0) {
            return -P_ETIMEDOUT;
        }
        if (errno != EINTR) {
            return -STAT_MapErrno(errno);
        }
        /* Interrupted, retry */
    }
}
}  // namespace

// ================================================================================================
// GLOBAL SCOPE
// ================================================================================================
TcpClient::TcpClient(const NetClientConfig& str_Config)
    : m_sz_serverIp(str_Config.sz_ServerIp),
      m_u16_port(str_Config.u16_Port),
      m_u32_timeoutMs(str_Config.u32_TimeoutMs) {}

int TcpClient::connect() {
    if (m_obj_socket.isOpen()) {
        return -P_EALREADY;  // Already connected
    }

    /* Ignore to a server that already closed (SIGPIPE). send() would fail with -P_EPIPE instead */
    std::signal(SIGPIPE, SIG_IGN);
    m_sz_readBuffer.clear();

    const int int_Ret = openConnection();
    if (int_Ret < 0) {
        m_obj_socket.close();  // leave nothing open, so connect() can be retried
    }

    return int_Ret;
}

int TcpClient::send(const std::string& sz_Data) {
    if (!m_obj_socket.isOpen()) {
        return -P_ENOTINIT;
    }

    /* Send it */
    size_t siz_Offset = 0;
    while (siz_Offset < sz_Data.size()) {
        size_t siz_Sent = 0;
        int    int_Ret =
            m_obj_socket.send(sz_Data.data() + siz_Offset, sz_Data.size() - siz_Offset, &siz_Sent);

        if (int_Ret < 0) {
            return int_Ret;
        }

        siz_Offset += siz_Sent;

        if (siz_Sent == 0) {
            /* The socket is full, wait until it has room again */
            int_Ret = net_waitFor(m_obj_socket.fd(), POLLOUT, m_u32_timeoutMs);
            if (int_Ret < 0) {
                return int_Ret;
            }
        }
    }

    return P_OK;
}

int TcpClient::read() {
    if (!m_obj_socket.isOpen()) {
        return -P_ENOTINIT;
    }
    if (m_sz_readBuffer.size() >= NET_CLIENT_MAX_READ_BUFFER) {
        return -P_ERANGE;
    }

    const size_t siz_AvailBytes =
        std::min(NET_CLIENT_READ_CHUNK_SIZE, NET_CLIENT_MAX_READ_BUFFER - m_sz_readBuffer.size());
    std::array<char, NET_CLIENT_READ_CHUNK_SIZE> arr_Chunk;

    while (true) {
        int int_Ret = net_waitFor(m_obj_socket.fd(), POLLIN, m_u32_timeoutMs);
        if (int_Ret < 0) {
            return int_Ret;
        }

        size_t siz_Received   = 0;
        bool   bol_PeerClosed = false;
        int_Ret =
            m_obj_socket.recv(arr_Chunk.data(), siz_AvailBytes, &siz_Received, &bol_PeerClosed);
        if (int_Ret < 0) {
            return int_Ret;
        }
        if (bol_PeerClosed) {
            m_obj_socket.close();  // the bytes already received stay in the buffer
            return -P_ECLOSED;
        }
        if (siz_Received > 0) {
            m_sz_readBuffer.append(arr_Chunk.data(), siz_Received);
            return P_OK;
        }
        /* Woken up with nothing to read, wait again */
    }
}

int TcpClient::receive(std::string** ptr_InBuff) {
    if (ptr_InBuff == nullptr) {
        return -P_EINVARG;
    }

    *ptr_InBuff = &m_sz_readBuffer;
    return P_OK;
}

void TcpClient::close() {
    m_obj_socket.close();
    m_sz_readBuffer.clear();
}

bool TcpClient::isConnected() const {
    return m_obj_socket.isOpen();
}

int TcpClient::openConnection() {
    /* Open the IPv4 TCP socket */
    int int_Ret = m_obj_socket.open();
    if (int_Ret < 0) {
        return int_Ret;
    }

    int_Ret = m_obj_socket.setNonBlocking();
    if (int_Ret < 0) {
        return int_Ret;
    }

    /* Initiate connection to the server */
    int_Ret = m_obj_socket.connect(m_sz_serverIp.c_str(), m_u16_port);
    if (int_Ret < 0) {
        return int_Ret;
    }

    /* Wait for socket is writable */
    int_Ret = net_waitFor(m_obj_socket.fd(), POLLOUT, m_u32_timeoutMs);
    if (int_Ret < 0) {
        return int_Ret;
    }

    return m_obj_socket.connectResult();
}

}  // namespace pumpkin::services
