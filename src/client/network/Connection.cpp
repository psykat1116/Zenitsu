/**
 * @file Connection.cpp
 * @brief Raw TCP socket code of zenitsu-cli. See Connection.h.
 */
#include "client/network/Connection.h"

#include <cerrno>
#include <cstring>
#include <iostream>

#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

#include "common/Socket.h"

namespace cli
{

    Connection::Connection(std::string host, int port) : host_(std::move(host)), port_(port) {}

    Connection::~Connection() { Close(); }

    bool Connection::IsConnected() const { return fd_ >= 0; }

    bool Connection::Connect()
    {
        Close();

        addrinfo hints{};
        hints.ai_family = AF_UNSPEC; // IPv4 or IPv6
        hints.ai_socktype = SOCK_STREAM;

        addrinfo *results = nullptr;
        int err = getaddrinfo(host_.c_str(), std::to_string(port_).c_str(), &hints, &results);
        if (err != 0)
        {
            std::cerr << "Could not resolve " << host_ << ": " << gai_strerror(err) << "\n";
            return false;
        }

        // Try each address until one accepts the connection.
        int last_errno = 0;
        for (addrinfo *ai = results; ai != nullptr; ai = ai->ai_next)
        {
            int fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (fd < 0)
            {
                last_errno = errno;
                continue;
            }
            if (::connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
            {
                fd_ = fd;
                break;
            }
            last_errno = errno;
            ::close(fd);
        }
        freeaddrinfo(results);

        if (fd_ < 0)
        {
            std::cerr << "Could not connect to Zenitsu at " << host_ << ":" << port_
                      << ": " << std::strerror(last_errno) << "\n";
            return false;
        }
        return true;
    }

    void Connection::Send(const std::string &bytes)
    {
        if (fd_ < 0 || !SendAll(fd_, bytes))
        {
            Close();
            throw ConnectionClosed();
        }
    }

    void Connection::Receive(std::string &out)
    {
        if (fd_ < 0)
            throw ConnectionClosed();

        char chunk[16384];
        ssize_t n;
        do
            n = ::recv(fd_, chunk, sizeof(chunk), 0);
        while (n < 0 && errno == EINTR);

        if (n <= 0)
        {
            Close();
            throw ConnectionClosed();
        }
        out.append(chunk, static_cast<size_t>(n));
    }

    void Connection::Close()
    {
        if (fd_ >= 0)
            ::close(fd_);
        fd_ = -1;
    }

} // namespace cli
