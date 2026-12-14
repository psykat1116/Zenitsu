/**
 * @file ClientHandler.h
 * @brief Sends plain commands to the server and gives back decoded replies.
 *
 * This is the only place where the client switches between "plain" data
 * and RESP bytes:
 *
 *   Send:    {"GET", "name"} --EncodeCommand--> RESP bytes --Connection--> server
 *   Receive: server --Connection--> RESP bytes --RespDecoder--> Reply
 *
 * The rest of the client (Session, Formatter) never sees RESP.
 */
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "client/network/Connection.h"
#include "client/protocol/Reply.h"
#include "client/protocol/Resp.h"

namespace cli
{

/**
 * @brief Joins the network layer (Connection) and the RESP layer (Resp).
 */
class ClientHandler
{
public:
    /**
     * @brief Stores where to connect. Does not connect yet.
     * @param host Server hostname or IP.
     * @param port Server port.
     */
    ClientHandler(std::string host, int port);

    /**
     * @brief Opens (or re-opens) the connection and clears old buffered bytes.
     * @return true if connected.
     */
    bool Connect();

    /// @brief Tells whether the connection is open.
    /// @return true if connected.
    bool IsConnected() const;

    /**
     * @brief Encodes a plain command as RESP and sends it.
     * @param args Command name and arguments, e.g. {"SET", "name", "Alice"}.
     * @throws ConnectionClosed if sending failed.
     */
    void Send(const std::vector<std::string> &args);

    /**
     * @brief Waits for the next reply and decodes it.
     * @return The decoded reply.
     * @throws ConnectionClosed   if the server closed the connection.
     * @throws std::runtime_error if the server sent invalid RESP.
     */
    std::unique_ptr<Reply> Receive();

    /**
     * @brief Sends a command and waits for its reply (Send() + Receive()).
     * @param args Command name and arguments.
     * @return The decoded reply.
     * @throws ConnectionClosed, std::runtime_error (see Send() and Receive()).
     */
    std::unique_ptr<Reply> Call(const std::vector<std::string> &args);

private:
    Connection connection_; ///< Moves raw bytes.
    RespDecoder decoder_;   ///< Turns raw bytes into replies.
};

} // namespace cli
