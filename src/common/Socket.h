/**
 * @file Socket.h
 * @brief Small socket helpers shared by the server and the client.
 */
#pragma once
#include <string>
#include <cerrno>

#include <poll.h>
#include <sys/socket.h>

/**
 * @brief Sends every byte of @p data, even if the socket accepts it in pieces.
 *
 * Retries after interrupts, and on a non-blocking socket waits (with poll)
 * until the socket can accept more data.
 *
 * @param fd   Socket to write to.
 * @param data Bytes to send.
 * @return true if everything was sent, false if the socket failed or closed.
 */
inline bool SendAll(int fd, const std::string &data)
{
    const char *p = data.data();
    size_t left = data.size();
    while (left > 0)
    {
        ssize_t n = send(fd, p, left, MSG_NOSIGNAL);
        if (n >= 0)
        {
            p += static_cast<size_t>(n);
            left -= static_cast<size_t>(n);
            continue;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            pollfd pfd{};
            pfd.fd = fd;
            pfd.events = POLLOUT;
            if (poll(&pfd, 1, -1) <= 0) return false;
            continue;
        }
        return false;
    }
    
    return true;
}
