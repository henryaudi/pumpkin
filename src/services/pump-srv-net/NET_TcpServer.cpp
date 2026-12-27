/**
 ******************************************************************************
 * @file    NET_TcpServer.cpp
 * @author  Shangjie Zheng
 * @brief   Single-threaded TCP server (non-blocking sockets + poll()).
 *          This file provides functions to:
 *           + Open a listening socket on the configured address
 *           + Accept clients and read/write their bytes
 *           + Call the app's receive handler when a client has input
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

#include "services/pump-srv-net/NET_TcpServer.hpp"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cinttypes>
#include <csignal>
#include <utility>
#include <vector>

#include "common/log/logger.hpp"
#include "common/stat/status.hpp"

LOG_MODULE_REGISTER(NET, LOG_LEVEL_DBG)

namespace pumpkin::services {

namespace {
// ================================================================================================
// PRIVATE SCOPE
// ================================================================================================

constexpr int         NET_POLL_TIMEOUT_MS  = 100;
constexpr size_t      NET_READ_CHUNK_SIZE  = 4096;
constexpr size_t      NET_WAKE_BUF_SIZE    = 64;
constexpr size_t      NET_MAX_WRITE_BUFFER = 1024 * 1024;  // 1 MB
constexpr size_t      NET_MAX_READ_BUFFER  = 1024 * 1024;  // 1 MB
constexpr size_t      NET_WRITE_HIGH_WATER = 256 * 1024;   // 256 KB
constexpr NetConnId_t NET_LISTEN_ID        = 0;            // The listening socket's connection ID
constexpr NetConnId_t NET_WAKE_ID          = UINT64_MAX;   // The wake pipe's connection ID

TcpServer*              net_ptr_server = nullptr;  // app's front door server, owned by NET
std::atomic<TcpServer*> net_atm_server{nullptr};   // same server, for NET_StopServer()
NetReceiveHandler_t     net_fn_onReceive = nullptr;
}  // namespace

// ================================================================================================
// GLOBAL SCOPE
// ================================================================================================
TcpServer::TcpServer(const NetServerConfig& str_NetConfig)
    : m_sz_bindIp(str_NetConfig.sz_BindIp), m_u16_port(str_NetConfig.u16_Port) {}

TcpServer::~TcpServer() {
    closeWakePipe();
}

int TcpServer::start() {
    if (m_obj_listen.isOpen()) {
        LOG_WRN("start() called on a server that is already started");
        return -P_EALREADY;
    }

    /* Writing to a client that already disconnected raises SIGPIPE, which kills the whole process
       by default. Ignore it (SIG_IGN), so send() just returns with an error instead */
    std::signal(SIGPIPE, SIG_IGN);

    int int_Result = openWakePipe();

    if (int_Result == P_OK) {
        int_Result = openListenSocket();
    }

    if (int_Result < 0) {
        m_obj_listen.close();
        closeWakePipe();
    }

    return int_Result;
}

int TcpServer::run(NetReceiveHandler_t fn_OnReceive) {
    if (!m_obj_listen.isOpen()) {
        return -P_ENOTINIT;
    }

    if (fn_OnReceive == nullptr) {
        LOG_ERR("run() called with a null receive handler");
        return -P_EINVARG;
    }

    m_fn_onReceive = fn_OnReceive;

    while (!m_atm_stopRequested) {
        /* Build the list of sockets to watch. vec_PollIds[i] is the connection of vec_PollFds[i],
           because poll() only gives the fds back */
        std::vector<pollfd>      vec_PollFds;
        std::vector<NetConnId_t> vec_PollIds;
        vec_PollFds.push_back(pollfd{m_obj_listen.fd(), POLLIN, 0});
        vec_PollIds.push_back(NET_LISTEN_ID);
        vec_PollFds.push_back(pollfd{m_fd_wakeRead, POLLIN, 0});
        vec_PollIds.push_back(NET_WAKE_ID);
        for (auto& pair_Entry : m_map_connections) {
            Connection& str_Connection = pair_Entry.second;
            int         int_Events     = 0;

            releaseHeld(str_Connection);

            /* Ask poll() to tell us when the client sends more, unless it's closing or its unsent
               replies are at or above NET_WRITE_HIGH_WATER */
            if (!str_Connection.bol_PeerClosed && !str_Connection.bol_CloseAfterWrite &&
                str_Connection.sz_WriteBuffer.size() < NET_WRITE_HIGH_WATER) {
                int_Events |= POLLIN;
            }

            /* If some of the write buffer may be sent, ask poll() to notify when the socket can
               send without waiting */
            if (str_Connection.siz_NumSendBytes > 0) {
                int_Events |= POLLOUT;
            }

            /* Add this connection to the list of sockets to watch */
            vec_PollFds.push_back(
                pollfd{str_Connection.obj_Socket.fd(), static_cast<short>(int_Events), 0});
            vec_PollIds.push_back(pair_Entry.first);
        }

        /* Sleep until a socket is ready or the timeout passes */
        const int int_Ready =
            poll(vec_PollFds.data(), static_cast<nfds_t>(vec_PollFds.size()), NET_POLL_TIMEOUT_MS);
        if (int_Ready < 0) {
            if (errno == EINTR) {
                continue;  // Interrupted by signal, retry poll()
            }
            LOG_ERR("poll() failed: %s (errno %d)", STAT_ToString(STAT_MapErrno(errno)), errno);
            m_fn_onReceive = nullptr;
            return -P_EIO;  // Exit the run loop on poll error
        }

        /* Handle ready sockets. Nothing is erased from the map until this loop is done, so
           str_Connection stays valid even while the handler runs */
        std::vector<NetConnId_t> vec_ConnsToClose;
        for (size_t siz_I = 0; siz_I < vec_PollFds.size(); ++siz_I) {
            const pollfd&     str_PollFd = vec_PollFds[siz_I];
            const NetConnId_t u64_ConnId = vec_PollIds[siz_I];
            if (str_PollFd.revents == 0) {
                continue;  // No events for this socket, skip to the next one
            }
            if (u64_ConnId == NET_LISTEN_ID) {
                acceptConnections();
                continue;  // New clients join the poll list next round
            }
            if (u64_ConnId == NET_WAKE_ID) {
                drainWakePipe();
                continue;  // release() runs for every client next round
            }

            Connection& str_Connection = m_map_connections.at(u64_ConnId);
            bool        bol_KeepOpen   = (str_PollFd.revents & (POLLERR | POLLNVAL)) == 0;

            /* 1. Write: send what is queued and not held */
            if (bol_KeepOpen && str_Connection.siz_NumSendBytes > 0) {
                const int int_Result = writeTo(str_Connection);
                if (int_Result < 0) {
                    LOG_DBG("client %" PRIu64 ": write failed: %s", u64_ConnId,
                            STAT_ToString(-int_Result));
                }
                bol_KeepOpen = (int_Result == P_OK);
            }

            /* 2. Read: save what arrived (POLLIN), or notice the peer hung up (POLLHUP) */
            if (bol_KeepOpen && !str_Connection.bol_CloseAfterWrite &&
                (str_PollFd.revents & (POLLIN | POLLHUP)) != 0) {
                const int int_Result = readFrom(u64_ConnId, str_Connection);
                if (int_Result < 0) {
                    LOG_DBG("client %" PRIu64 ": read failed: %s", u64_ConnId,
                            STAT_ToString(-int_Result));
                }
                bol_KeepOpen = (int_Result == P_OK);
            }

            /* 3. Handle: give the input to the handler; its replies go through queue() and are sent
               by step 1 of the next round */
            if (bol_KeepOpen) {
                handleInput(u64_ConnId, str_Connection);
            }

            /* Close once everything is sent, if the peer has closed its side or we were asked to
               close after writing */
            if (bol_KeepOpen &&
                (str_Connection.bol_PeerClosed || str_Connection.bol_CloseAfterWrite) &&
                str_Connection.sz_WriteBuffer.empty()) {
                bol_KeepOpen = false;
            }
            if (!bol_KeepOpen) {
                vec_ConnsToClose.push_back(u64_ConnId);
            }
        }

        /* Erase only now, after the loop above no longer holds references into the map */
        for (const NetConnId_t u64_ConnIdToClose : vec_ConnsToClose) {
            closeFinishedConnections(u64_ConnIdToClose);
        }
    }

    m_fn_onReceive = nullptr;
    return P_OK;
}

void TcpServer::stop() {
    m_atm_stopRequested = true;
}

int TcpServer::receive(NetConnId_t u64_ConnId, std::string** ptr_InBuff) {
    if (ptr_InBuff == nullptr) {
        return -P_EINVARG;
    }

    const auto it_Conn = m_map_connections.find(u64_ConnId);
    if (it_Conn == m_map_connections.end()) {
        return -P_EINVARG;
    }

    *ptr_InBuff = &it_Conn->second.sz_ReadBuffer;
    return P_OK;
}

int TcpServer::queue(NetConnId_t u64_ConnId, const std::string& sz_Data) {
    return queueHeld(u64_ConnId, sz_Data, 0);
}

int TcpServer::queueHeld(NetConnId_t u64_ConnId, const std::string& sz_Data, uint64_t u64_WaitSeq) {
    const auto it_Conn = m_map_connections.find(u64_ConnId);
    if (it_Conn == m_map_connections.end() || it_Conn->second.bol_CloseAfterWrite) {
        return -P_EINVARG;
    }

    Connection& str_Connection = it_Conn->second;

    /* Accept the whole message or none of it. Only this function adds to the write buffer, so it
       never holds more than NET_MAX_WRITE_BUFFER and siz_Free can't go negative */
    const size_t siz_Free = NET_MAX_WRITE_BUFFER - str_Connection.sz_WriteBuffer.size();
    if (sz_Data.size() > siz_Free) {
        LOG_WRN("client %" PRIu64 ": %zu bytes don't fit in the write buffer (%zu free)",
                u64_ConnId, sz_Data.size(), siz_Free);
        return -P_ERANGE;
    }

    /* Queue it: run() writes it to the socket on its next round, or once it is released */
    str_Connection.sz_WriteBuffer += sz_Data;
    std::deque<HeldBytes>& deq_HeldQueue = str_Connection.deq_HeldBytesQueue;
    if (deq_HeldQueue.empty() && u64_WaitSeq <= m_atm_releasedSeq.load()) {
        str_Connection.siz_NumSendBytes += sz_Data.size();
    } else if (!deq_HeldQueue.empty() && u64_WaitSeq <= deq_HeldQueue.back().u64_WaitSeq) {
        deq_HeldQueue.back().siz_NumBytes += sz_Data.size();
    } else {
        deq_HeldQueue.push_back({HeldBytes{sz_Data.size(), u64_WaitSeq}});
    }

    return P_OK;
}

void TcpServer::release(uint64_t u64_ReleasedSeq) {
    if (u64_ReleasedSeq <= m_atm_releasedSeq.load()) {
        return;
    }

    /* Store first, then wake: once run() sees the byte, it also sees the new number. If the pipe is
       full, write() fails, but then run() is about to wake up anyway */
    m_atm_releasedSeq.store(u64_ReleasedSeq);
    const char    ch_Dummy        = 0;
    const ssize_t ssiz_NumWritten = write(m_fd_wakeWrite, &ch_Dummy, sizeof(ch_Dummy));

    static_cast<void>(ssiz_NumWritten);  // so compiler don't complain
}

int TcpServer::close(NetConnId_t u64_ConnId) {
    const auto it_Conn = m_map_connections.find(u64_ConnId);
    if (it_Conn == m_map_connections.end()) {
        return -P_EINVARG;
    }

    /* Only mark it: run() closes the socket once the queued bytes are sent */
    it_Conn->second.sz_ReadBuffer.clear();
    it_Conn->second.bol_CloseAfterWrite = true;
    return P_OK;
}

uint16_t TcpServer::port() const {
    return m_u16_port;
}

// ================================================================================================
// PRIVATE SCOPE
// ================================================================================================
int TcpServer::openWakePipe() {
    int arr_WakeFds[2] = {-1, -1};
    if (pipe(arr_WakeFds) == -1) {
        const int int_Errno = errno;
        LOG_ERR("pipe() failed: %s (errno %d)", STAT_ToString(STAT_MapErrno(int_Errno)), int_Errno);
        return -STAT_MapErrno(int_Errno);
    }

    for (const int fd_WakeFd : arr_WakeFds) {
        const int int_StFlags = fcntl(fd_WakeFd, F_GETFL, 0);
        const int int_FdFlags = fcntl(fd_WakeFd, F_GETFD, 0);
        /* Non-blocking: a full pipe never freezes the waker, and draining stops at EAGAIN.
           Close-on-exec: 2nd pumpkin process doesn't inherit the pipe */
        if (int_StFlags == -1 || int_FdFlags == -1 ||
            fcntl(fd_WakeFd, F_SETFL, int_StFlags | O_NONBLOCK) == -1 ||
            fcntl(fd_WakeFd, F_SETFD, int_FdFlags | FD_CLOEXEC) == -1) {
            const int int_Errno = errno;
            LOG_ERR("fcntl() on the wake pipe failed: %s (errno %d)",
                    STAT_ToString(STAT_MapErrno(int_Errno)), int_Errno);
            ::close(arr_WakeFds[0]);
            ::close(arr_WakeFds[1]);
            return -STAT_MapErrno(int_Errno);
        }
    }

    m_fd_wakeRead  = arr_WakeFds[0];
    m_fd_wakeWrite = arr_WakeFds[1];

    return P_OK;
}

void TcpServer::closeWakePipe() {
    if (m_fd_wakeRead == -1) {
        return;
    }
    ::close(m_fd_wakeRead);
    ::close(m_fd_wakeWrite);
    m_fd_wakeRead  = -1;
    m_fd_wakeWrite = -1;
}

void TcpServer::drainWakePipe() {
    char    arr_WakeBytes[NET_WAKE_BUF_SIZE];
    ssize_t ssiz_NumRead = 0;

    do {
        ssiz_NumRead = ::read(m_fd_wakeRead, arr_WakeBytes, sizeof(arr_WakeBytes));
    } while (ssiz_NumRead > 0);
}

void TcpServer::releaseHeld(Connection& str_Conn) {
    const uint64_t u64_ReleaseSeq = m_atm_releasedSeq.load();
    while (!str_Conn.deq_HeldBytesQueue.empty() &&
           str_Conn.deq_HeldBytesQueue.front().u64_WaitSeq <= u64_ReleaseSeq) {
        str_Conn.siz_NumSendBytes += str_Conn.deq_HeldBytesQueue.front().siz_NumBytes;
        str_Conn.deq_HeldBytesQueue.pop_front();
    }
}

int TcpServer::openListenSocket() {
    /* Create the listening socket (IPv4, TCP) */
    int int_Ret = m_obj_listen.open();
    if (int_Ret < 0) {
        LOG_ERR("socket() failed: %s (errno %d)", STAT_ToString(-int_Ret), errno);
        return int_Ret;
    }

    /* Allow restarting the server right away on the same port */
    int_Ret = m_obj_listen.setReuseAddress();
    if (int_Ret < 0) {
        LOG_ERR("setsockopt() failed: %s (errno %d)", STAT_ToString(-int_Ret), errno);
        return int_Ret;
    }

    /* Bind the listening socket to the specified IP address and port */
    int_Ret = m_obj_listen.bind(m_sz_bindIp.c_str(), m_u16_port);
    if (int_Ret == -P_EINVARG) {
        LOG_ERR("invalid IP address %s: %s", m_sz_bindIp.c_str(), STAT_ToString(P_EINVARG));
        return int_Ret;
    }
    if (int_Ret < 0) {
        LOG_ERR("bind() to %s:%hu failed: %s (errno %d)", m_sz_bindIp.c_str(), m_u16_port,
                STAT_ToString(-int_Ret), errno);
        return int_Ret;
    }

    /* Start listening for incoming connections */
    int_Ret = m_obj_listen.listen();
    if (int_Ret < 0) {
        LOG_ERR("listen() failed: %s (errno %d)", STAT_ToString(-int_Ret), errno);
        return int_Ret;
    }

    /* Set the listening socket to non-blocking mode */
    int_Ret = m_obj_listen.setNonBlocking();
    if (int_Ret < 0) {
        LOG_ERR("fcntl() on the listening socket failed: %s (errno %d)", STAT_ToString(-int_Ret),
                errno);
        return int_Ret;
    }

    /* Get the port actually bound to */
    int_Ret = m_obj_listen.localPort(&m_u16_port);
    if (int_Ret < 0) {
        LOG_ERR("getsockname() failed: %s (errno %d)", STAT_ToString(-int_Ret), errno);
        return int_Ret;
    }

    LOG_INF("listening on %s:%hu", m_sz_bindIp.c_str(), m_u16_port);
    if (m_sz_bindIp != NET_DEFAULT_BIND_IP) {
        LOG_WRN(
            "bound to %s, not localhost: other machines can connect, and there is no "
            "authentication yet",
            m_sz_bindIp.c_str());
    }
    return P_OK;
}

void TcpServer::acceptConnections() {
    /* Several clients may be waiting to connect: accept until none are left */
    while (true) {
        TcpSocket obj_Sock;
        const int int_Ret = m_obj_listen.accept(&obj_Sock);
        if (int_Ret < 0) {
            LOG_ERR("accept() failed: %s (errno %d)", STAT_ToString(-int_Ret), errno);
            return;
        }
        if (!obj_Sock.isOpen()) {
            return;  // No client in the backlog to accept.
        }

        /* Configure the client socket */
        const int fd_Sock = obj_Sock.fd();
        const int int_Res = obj_Sock.setNonBlocking();
        if (int_Res < 0) {
            LOG_ERR("fcntl() on client fd %d failed: %s (errno %d)", fd_Sock,
                    STAT_ToString(-int_Res), errno);
            continue;
        }

        /* Successfully accepted and configured: give it a fresh id */
        const NetConnId_t u64_ConnId = m_u64_nextConnId++;
        Connection        str_Connection;
        str_Connection.obj_Socket = std::move(obj_Sock);
        m_map_connections.emplace(u64_ConnId, std::move(str_Connection));
        LOG_DBG("client %" PRIu64 " connected (fd %d)", u64_ConnId, fd_Sock);
    }
}

int TcpServer::readFrom(NetConnId_t u64_ConnId, Connection& str_Connection) {
    std::array<char, NET_READ_CHUNK_SIZE> arr_Chunks;
    size_t                                siz_Received   = 0;
    bool                                  bol_PeerClosed = false;
    /* Receive data from the socket into arr_Chunks */
    const int int_Ret = str_Connection.obj_Socket.recv(arr_Chunks.data(), arr_Chunks.size(),
                                                       &siz_Received, &bol_PeerClosed);
    if (int_Ret < 0) {
        return int_Ret;
    }
    if (bol_PeerClosed) {
        str_Connection.bol_PeerClosed = true;
        return P_OK;
    }
    if (siz_Received == 0) {
        return P_OK;  // Nothing to read right now
    }

    /* If we have enough space, append the received data to the connection's read buffer */
    if (str_Connection.sz_ReadBuffer.size() + siz_Received > NET_MAX_READ_BUFFER) {
        LOG_WRN("client %" PRIu64 ": unused input would exceed %zu bytes, closing", u64_ConnId,
                NET_MAX_READ_BUFFER);
        return -P_ERANGE;
    }

    str_Connection.sz_ReadBuffer.append(arr_Chunks.data(), siz_Received);
    return P_OK;
}

int TcpServer::writeTo(Connection& str_Connection) {
    size_t    siz_NumBytesSent = 0;
    const int int_Ret          = str_Connection.obj_Socket.send(
        str_Connection.sz_WriteBuffer.data(), str_Connection.siz_NumSendBytes, &siz_NumBytesSent);
    if (int_Ret < 0) {
        return int_Ret;
    }

    /* Drop what was sent, keep the rest for the next POLLOUT */
    str_Connection.sz_WriteBuffer.erase(0, siz_NumBytesSent);
    str_Connection.siz_NumSendBytes -= siz_NumBytesSent;

    return P_OK;
}

void TcpServer::handleInput(NetConnId_t u64_ConnId, Connection& str_Connection) {
    /* The handler uses at most one request per call. Keep calling it while:
        - read buffer still has bytes and the handler didn't close the client
        - unsent replies are below NET_WRITE_HIGH_WATER
    */
    while (!str_Connection.sz_ReadBuffer.empty() && !str_Connection.bol_CloseAfterWrite &&
           str_Connection.sz_WriteBuffer.size() < NET_WRITE_HIGH_WATER) {
        const size_t siz_CurrRd = str_Connection.sz_ReadBuffer.size();
        m_fn_onReceive(u64_ConnId);
        if (str_Connection.sz_ReadBuffer.size() == siz_CurrRd) {
            return;  // No new bytes in the read buffer
        }
    }
}

void TcpServer::closeFinishedConnections(NetConnId_t u64_ConnId) {
    LOG_DBG("client %" PRIu64 " closed", u64_ConnId);
    m_map_connections.erase(u64_ConnId);
}

// ================================================================================================
// GLOBAL SCOPE
// ================================================================================================

int NET_Init(const NetServerConfig& str_NetConfig, NetReceiveHandler_t fn_OnReceive) {
    if (net_ptr_server != nullptr) {
        LOG_WRN("NET_Init() called while a server already exists");
        return -P_EALREADY;
    }
    if (fn_OnReceive == nullptr) {
        LOG_ERR("NET_Init() called with a NULL receive handler");
        return -P_EINVARG;
    }

    /* Instantiate and attempt to start server */
    TcpServer* ptr_NewServer = new TcpServer(str_NetConfig);
    const int  int_Ret       = ptr_NewServer->start();
    if (int_Ret < 0) {
        if (int_Ret == -P_EADDRINUSE) {
            LOG_ERR("port %hu is in use; pick another with --port, or --port 0 for any free port",
                    str_NetConfig.u16_Port);
        }
        delete ptr_NewServer;
        return int_Ret;
    }

    /* Server started, link it to the global pointer */
    net_ptr_server = ptr_NewServer;
    net_atm_server.store(net_ptr_server);
    net_fn_onReceive = fn_OnReceive;

    return P_OK;
}

int NET_RunServer() {
    if (net_ptr_server == nullptr) {
        return -P_ENOTINIT;
    }

    return net_ptr_server->run(net_fn_onReceive);
}

void NET_StopServer() {
    /* Signal the server to stop */
    TcpServer* ptr_AtomServer = net_atm_server.load();
    if (ptr_AtomServer != nullptr) {
        ptr_AtomServer->stop();
    }
}

int NET_Receive(NetConnId_t u64_ConnId, std::string** ptr_InBuff) {
    if (net_ptr_server == nullptr) {
        return -P_ENOTINIT;
    }

    return net_ptr_server->receive(u64_ConnId, ptr_InBuff);
}

int NET_Queue(NetConnId_t u64_ConnId, const std::string& sz_Data) {
    if (net_ptr_server == nullptr) {
        return -P_ENOTINIT;
    }

    return net_ptr_server->queue(u64_ConnId, sz_Data);
}

int NET_QueueHeld(NetConnId_t u64_ConnId, const std::string& sz_Data, uint64_t u64_WaitSeq) {
    if (net_ptr_server == nullptr) {
        return -P_ENOTINIT;
    }

    return net_ptr_server->queueHeld(u64_ConnId, sz_Data, u64_WaitSeq);
}

void NET_Release(uint64_t u64_ReleaseSeq) {
    TcpServer* ptr_AtomServer = net_atm_server.load();
    if (ptr_AtomServer == nullptr) {
        return;
    }

    ptr_AtomServer->release(u64_ReleaseSeq);
}

int NET_Close(NetConnId_t u64_ConnId) {
    if (net_ptr_server == nullptr) {
        return -P_ENOTINIT;
    }
    return net_ptr_server->close(u64_ConnId);
}

int NET_GetPort(uint16_t* ptr_Port) {
    if (net_ptr_server == nullptr) {
        return -P_ENOTINIT;
    }
    if (ptr_Port == nullptr) {
        return -P_EINVARG;
    }

    *ptr_Port = net_ptr_server->port();
    return P_OK;
}

void NET_DeinitServer() {
    /* 1. Clear the atomic pointer */
    net_atm_server.store(nullptr);

    /* 2. Delete the actual server */
    delete net_ptr_server;
    net_ptr_server   = nullptr;
    net_fn_onReceive = nullptr;
}

}  // namespace pumpkin::services
