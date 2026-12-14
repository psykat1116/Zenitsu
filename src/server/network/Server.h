/**
 * @file Server.h
 * @brief The network layer: accepts clients and feeds their commands to the CommandHandler.
 */
#pragma once
#include "server/handler/CommandHandler.h"

/**
 * @brief A single-threaded TCP server built on Linux epoll.
 *
 * One loop waits for any socket to become readable, reads the bytes, splits
 * them into complete RESP commands, and passes each one to the CommandHandler.
 * The handler's reply is written back to the same client.
 */
class ZenitsuServer
{
private:
    int epfd;                ///< epoll instance that watches all sockets.
    int master_fd;           ///< Socket to our master (replicas only), or -1.
    int server_fd;           ///< Listening socket that accepts new clients.
    CommandHandler &handler; ///< Runs the commands.

    /**
     * @brief Makes a socket non-blocking, so reads and writes never pause the loop.
     * @param fd Socket to change.
     */
    void SetNonblocking(int fd);

    /**
     * @brief Finds how many bytes the next complete RESP command takes up.
     *
     * Several commands can arrive in one read; this tells where the first
     * one ends.
     *
     * @param buf    Bytes received from a client.
     * @param offset Where the command starts in @p buf (must be a `*`).
     * @return Length of the command in bytes, or 0 if it is incomplete or not a RESP array.
     */
    static size_t FindCommandLength(const std::string &buf, size_t offset);

public:
    /**
     * @brief Creates the server. Nothing is opened until Start().
     * @param h         Handler that runs every command.
     * @param master_fd Already-connected socket to the master (replicas only), or -1.
     */
    explicit ZenitsuServer(CommandHandler &h, int master_fd = -1);

    /**
     * @brief Opens the listening socket and sets up epoll.
     * @param port TCP port to listen on.
     * @return true on success; false (after printing why) if the port could not be used.
     */
    bool Start(int port);

    /**
     * @brief Runs the event loop forever.
     *
     * Each turn: wait for activity (or the next blocking-command timeout),
     * accept new clients, read and run commands, drop disconnected clients,
     * answer clients whose BLPOP/XREAD timed out, and finish pending WAITs.
     */
    void Run();

    /// @brief Closes the listening socket and the epoll instance.
    ~ZenitsuServer();
};
