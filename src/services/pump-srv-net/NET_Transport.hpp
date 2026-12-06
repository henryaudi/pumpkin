/**
 ******************************************************************************
 * @file    NET_Transport.hpp
 * @author  Shangjie Zheng
 * @brief   Client-side byte transport: public interface.
 *          This file declares:
 *           + NetTransport: one connection to one server that moves bytes;
 *             implemented by TcpClient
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
#ifndef PUMPKIN_NET_TRANSPORT_HPP_
#define PUMPKIN_NET_TRANSPORT_HPP_

#include <string>

namespace pumpkin::services {

class NetTransport {
public:
    virtual ~NetTransport() = default;

    /**
     * @brief Connects to the server this transport was created for.
     *
     * @return P_OK; -P_EALREADY if already connected; another negative P_E* code on failure.
     */
    virtual int connect() = 0;

    /**
     * @brief Sends all of the bytes.
     *
     * @param sz_Data The data to be sent.
     *
     * @return P_OK once every byte is sent; a negative P_E* code on failure.
     */
    virtual int send(const std::string& sz_Data) = 0;

    /**
     * @brief Waits for new bytes from the server and adds them to the read buffer.
     *
     * @return P_OK if bytes were added; -P_ETIMEDOUT, -P_ECLOSED or another negative P_E* code.
     */
    virtual int read() = 0;
    /**
     * @brief Gives the bytes received that nobody has used yet. The caller removes what it uses.
     *
     * @param ptr_InBuff Receives a pointer to the read buffer. Valid while the transport exists.
     *
     * @return P_OK; -P_EINVARG for a NULL pointer.
     */
    virtual int receive(std::string** ptr_InBuff) = 0;

    /**
     * @brief Closes the connection and drops unused bytes. Harmless if not connected.
     */
    virtual void close() = 0;

    /**
     * @brief Tells whether the transport is connected.
     */
    virtual bool isConnected() const = 0;
};

}  // namespace pumpkin::services

#endif  // PUMPKIN_NET_TRANSPORT_HPP_
