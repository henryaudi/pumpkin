/**
 ******************************************************************************
 * @file    API_Client.hpp
 * @author  Shangjie Zheng
 * @brief   Pumpkin client API (API): public interface.
 *          This file declares:
 *           + ApiClient: runs requests on Pumpkin; implemented by ApiConnection
 *             (one server)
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
#ifndef PUMPKIN_API_CLIENT_HPP_
#define PUMPKIN_API_CLIENT_HPP_

#include <string>

#include "services/pump-srv-pwp/PWP_Message.hpp"

namespace pumpkin::applications {

class ApiClient {
public:
    virtual ~ApiClient() = default;

    /**
     * @brief Sends one request and waits for its reply.
     *
     * @param str_Request The request to run.
     * @param ptr_Reply   Receives the server's reply. An RPL_ERROR reply is still P_OK here: the
     *                    request got an answer.
     *
     * @return P_OK if a reply was received; -P_EINVARG for a NULL pointer or a request that can't
     *         be encoded; -P_ENOTINIT if not connected; -P_ETIMEDOUT, -P_ECLOSED or another
     *         negative P_E* code if the connection failed (it is closed then).
     */
    virtual int execute(const services::PwpRequest& str_Request, services::PwpReply* ptr_Reply) = 0;

    /**
     * @brief Checks that the server answers.
     *
     * @return P_OK; a negative P_E* code from execute(), or from the server's error reply.
     */
    int ping();

    /**
     * @brief Reads the value of a key.
     *
     * @param sz_Key    The key.
     * @param ptr_Value Receives the value. Left unchanged if the key is not found.
     * @param ptr_Found Set to true if the key exists, false otherwise.
     *
     * @return P_OK (check *ptr_Found); -P_EINVARG for a NULL pointer; a negative P_E* code from
     *         execute(), or from the server's error reply.
     */
    int get(const std::string& sz_Key, std::string* ptr_Value, bool* ptr_Found);

    /**
     * @brief Stores a value under a key, replacing any old value.
     *
     * @param sz_Key   The key.
     * @param sz_Value The value.
     *
     * @return P_OK; a negative P_E* code from execute(), or from the server's error reply.
     */
    int set(const std::string& sz_Key, const std::string& sz_Value);

    /**
     * @brief Removes a key.
     *
     * @param sz_Key      The key.
     * @param ptr_Deleted Set to true if the key existed, false if not.
     *
     * @return P_OK (check *ptr_Deleted); -P_EINVARG for a NULL pointer; a negative P_E* code from
     *         execute(), or from the server's error reply.
     */
    int del(const std::string& sz_Key, bool* ptr_Deleted);
};

}  // namespace pumpkin::applications

#endif  // PUMPKIN_API_CLIENT_HPP_
