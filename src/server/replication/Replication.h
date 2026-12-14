/**
 * @file Replication.h
 * @brief The replica side of replication: connecting to a master and doing the handshake.
 */
#pragma once
#include <string>
#include <unistd.h>

/**
 * @brief Connects this server (a replica) to its master.
 *
 * The handshake is: PING -> REPLCONF listening-port -> REPLCONF capa psync2
 * -> PSYNC ? -1. The master then sends an RDB snapshot, which is read and
 * skipped. After that, the socket carries the master's write commands.
 */
class Replication
{
public:
    /**
     * @brief Remembers who the master is. Does not connect yet.
     * @param master_host Master's hostname or IP (from `--replicaof`).
     * @param master_port Master's port (from `--replicaof`).
     * @param my_port     The port this replica listens on (sent in REPLCONF).
     */
    Replication(const std::string &master_host, int master_port, int my_port)
        : master_host_(master_host), master_port_(master_port), my_port_(my_port), fd_(-1) {}

    /// @brief Closes the connection to the master, if open.
    ~Replication()
    {
        if (fd_ >= 0)
            close(fd_);
    }

    /**
     * @brief Connects to the master and runs the full handshake.
     * @return The connected socket, or -1 if the connection failed.
     */
    int connect_to_master();

    /// @brief Gets the socket to the master.
    /// @return The socket, or -1 if not connected.
    int get_fd() const { return fd_; }

private:
    std::string master_host_; ///< Master's hostname or IP.
    int master_port_;         ///< Master's port.
    int my_port_;             ///< Our own listening port.
    int fd_;                  ///< Socket to the master, or -1.

    /**
     * @brief Opens a TCP connection to the master (resolving the hostname if needed).
     * @return true if connected.
     */
    bool connect_socket();

    /// @brief Handshake step 1: sends PING and waits for the answer.
    void send_ping();

    /// @brief Handshake step 2: sends REPLCONF listening-port and REPLCONF capa psync2.
    void send_replconf();

    /**
     * @brief Handshake step 3: sends PSYNC ? -1 and reads the reply.
     *
     * Reads the `+FULLRESYNC ...` line and then the RDB snapshot that
     * follows it, so the socket is ready for normal replication traffic.
     */
    void send_psync();
};
