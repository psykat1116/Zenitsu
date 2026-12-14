/**
 * @file Connection.h
 * @brief The network layer of zenitsu-cli: opens a TCP socket and moves raw bytes.
 *
 * This class knows nothing about commands or RESP. It only sends
 * bytes and receives bytes. Encoding and decoding live in Resp.h, and
 * ClientHandler.h joins the two together.
 */
#pragma once

#include <stdexcept>
#include <string>

namespace cli
{

/**
 * @brief Thrown when the server closes the connection (or the socket breaks).
 */
class ConnectionClosed : public std::runtime_error
{
public:
    /// @brief Creates the error with a fixed, user-friendly message.
    ConnectionClosed() : std::runtime_error("Server closed the connection") {}
};

/**
 * @brief Owns one TCP socket to the server.
 */
class Connection
{
public:
    /**
     * @brief Stores where to connect. Does not open the socket yet.
     * @param host Hostname or IP address of the server.
     * @param port TCP port of the server.
     */
    Connection(std::string host, int port);

    /// @brief Closes the socket if it is still open.
    ~Connection();

    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;

    /**
     * @brief Opens (or re-opens) the socket to the server.
     *
     * Any old socket is closed first. On failure a message is printed to stderr.
     *
     * @return true if connected, false otherwise.
     */
    bool Connect();

    /// @brief Tells whether the socket is currently open.
    /// @return true if connected.
    bool IsConnected() const;

    /**
     * @brief Sends all the given bytes to the server.
     * @param bytes Data to send (already encoded).
     * @throws ConnectionClosed if the data could not be sent.
     */
    void Send(const std::string &bytes);

    /**
     * @brief Waits until some bytes arrive, then appends them to @p out.
     *
     * May return only part of a reply; the caller keeps calling until it
     * has enough.
     *
     * @param out Buffer that the received bytes are appended to.
     * @throws ConnectionClosed if the server closed the connection.
     */
    void Receive(std::string &out);

    /// @brief Closes the socket (safe to call when already closed).
    void Close();

private:
    std::string host_; ///< Server hostname or IP.
    int port_;         ///< Server port.
    int fd_ = -1;      ///< Socket file descriptor, or -1 when not connected.
};

} // namespace cli
