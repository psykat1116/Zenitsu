/**
 * @file Server.cpp
 * @brief Event loop: accepting clients, reading commands, sending replies. See Server.h.
 */
#include "common/Socket.h"
#include "server/network/Server.h"

#include <iostream>
#include <fcntl.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/epoll.h>
#include <sys/socket.h>

using namespace std;

ZenitsuServer::ZenitsuServer(CommandHandler &h, int master_fd) : epfd(-1), master_fd(master_fd), server_fd(-1), handler(h) {}

ZenitsuServer::~ZenitsuServer()
{
    if (epfd >= 0)
        close(epfd);
    if (server_fd >= 0)
        close(server_fd);
}

size_t ZenitsuServer::FindCommandLength(const string &buf, size_t offset)
{
    if (offset >= buf.size() || buf[offset] != '*')
        return 0;

    size_t eol = buf.find("\r\n", offset);
    if (eol == string::npos)
        return 0;

    int argc = stoi(buf.substr(offset + 1, eol - offset - 1));
    size_t pos = eol + 2;

    for (int i = 0; i < argc; i++)
    {
        if (pos >= buf.size() || buf[pos] != '$')
            return 0;
        eol = buf.find("\r\n", pos);
        if (eol == string::npos)
            return 0;
        int len = stoi(buf.substr(pos + 1, eol - pos - 1));
        pos = eol + 2 + len + 2;
        if (pos > buf.size())
            return 0;
    }

    return pos - offset;
}

void ZenitsuServer::SetNonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

bool ZenitsuServer::Start(int port)
{
    server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0)
    {
        cerr << "Failed to create server socket\n";
        return false;
    }

    SetNonblocking(server_fd);

    int reuse = 1;
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0)
    {
        cerr << "setsockopt failed\n";
        return false;
    }

    struct sockaddr_in server_addr;
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(port);
    server_addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(server_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) != 0)
    {
        cerr << "Failed to bind to port " << port << "\n";
        return false;
    }

    if (listen(server_fd, 5) != 0)
    {
        cerr << "listen failed\n";
        return false;
    }

    epfd = epoll_create1(0);
    epoll_event ev;
    ev.events = EPOLLIN;
    ev.data.fd = server_fd;
    epoll_ctl(epfd, EPOLL_CTL_ADD, server_fd, &ev);

    if (master_fd >= 0)
    {
        epoll_event mev;
        mev.events = EPOLLIN;
        mev.data.fd = master_fd;
        epoll_ctl(epfd, EPOLL_CTL_ADD, master_fd, &mev);
    }

    return true;
}

void ZenitsuServer::Run()
{
    cout << "Waiting for a client to connect...\n";

    char buffer[65536];
    epoll_event events[64];
    while (true)
    {
        int wait = handler.GetNextTimeOutMs();
        int nfds = epoll_wait(epfd, events, 64, wait);

        for (int i = 0; i < nfds; i++)
        {
            int fd = events[i].data.fd;
            if (fd == server_fd)
            {
                struct sockaddr_in client_addr;
                socklen_t client_addr_len = sizeof(client_addr);
                int client_fd = accept(server_fd, (struct sockaddr *)&client_addr, &client_addr_len);
                if (client_fd >= 0)
                {
                    SetNonblocking(client_fd);
                    epoll_event cev;
                    cev.events = EPOLLIN;
                    cev.data.fd = client_fd;
                    epoll_ctl(epfd, EPOLL_CTL_ADD, client_fd, &cev);
                }
            }
            else
            {
                handler.SetClient(fd);
                ssize_t bytes_received = recv(fd, buffer, sizeof(buffer), 0);
                if (bytes_received <= 0)
                {
                    cout << "Client disconnected: fd = " << fd << "\n";
                    handler.OnClientDisconnect(fd);
                    if (fd == master_fd)
                        master_fd = -1;

                    close(fd);
                    epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
                }
                else
                {
                    string buf(buffer, bytes_received);
                    size_t offset = 0;
                    while (offset < buf.size())
                    {
                        size_t cmd_len = FindCommandLength(buf, offset);
                        if (cmd_len == 0)
                            break;

                        string cmd = buf.substr(offset, cmd_len);
                        offset += cmd_len;

                        string response = handler.Process(cmd);
                        if (!response.empty() && fd != master_fd)
                            SendAll(fd, response);
                    }
                }
            }
        }

        vector<int> timed_out = handler.CollectTimedOutClients();
        for (int tfd : timed_out)
            SendAll(tfd, "*-1\r\n");

        handler.FlushPendingWait();
    }
}
