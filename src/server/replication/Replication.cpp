/**
 * @file Replication.cpp
 * @brief Replica-to-master handshake. See Replication.h.
 */
#include "server/replication/Replication.h"

#include <cstring>
#include <iostream>
#include <vector>
#include <netdb.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>

using namespace std;

bool Replication::connect_socket()
{
    fd_ = socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ < 0)
    {
        cerr << "Failed to create socket for master connection\n";
        return false;
    }

    struct sockaddr_in addr;
    addr.sin_family = AF_INET;
    addr.sin_port = htons(master_port_);

    if (inet_pton(AF_INET, master_host_.c_str(), &addr.sin_addr) <= 0)
    {
        struct hostent *he = gethostbyname(master_host_.c_str());
        if (he == nullptr)
        {
            cerr << "Failed to resolve master host: " << master_host_ << "\n";
            close(fd_);
            fd_ = -1;
            return false;
        }
        memcpy(&addr.sin_addr.s_addr, he->h_addr, he->h_length);
    }

    if (connect(fd_, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        cerr << "Failed to connect to master\n";
        close(fd_);
        fd_ = -1;
        return false;
    }

    return true;
}

void Replication::send_ping()
{
    const string ping = "*1\r\n$4\r\nPING\r\n";
    send(fd_, ping.c_str(), ping.size(), 0);

    char buf[64] = {0};
    int n = recv(fd_, buf, sizeof(buf) - 1, 0);
    if (n > 0)
        cout << "Master replied: " << buf;
}

void Replication::send_replconf()
{
    string config1 = "*3\r\n$8\r\nREPLCONF\r\n$14\r\nlistening-port\r\n$" + to_string(to_string(my_port_).size()) + "\r\n" + to_string(my_port_) + "\r\n";
    send(fd_, config1.c_str(), config1.size(), 0);

    char buf[64] = {0};
    int n = recv(fd_, buf, sizeof(buf) - 1, 0);
    if (n > 0)
        cout << "Master replied: " << buf;

    const string config2 = "*3\r\n$8\r\nREPLCONF\r\n$4\r\ncapa\r\n$6\r\npsync2\r\n";
    send(fd_, config2.c_str(), config2.size(), 0);

    memset(buf, 0, sizeof(buf));
    n = recv(fd_, buf, sizeof(buf) - 1, 0);
    if (n > 0)
        cout << "Master replied: " << buf;
}

void Replication::send_psync()
{
    const string sync = "*3\r\n$5\r\nPSYNC\r\n$1\r\n?\r\n$2\r\n-1\r\n";
    send(fd_, sync.c_str(), sync.size(), 0);

    string line;
    char c;
    while (recv(fd_, &c, 1, 0) > 0)
    {
        line += c;
        if (line.size() >= 2 && line[line.size() - 2] == '\r' && line.back() == '\n')
            break;
    }

    string rdb_header;
    while (recv(fd_, &c, 1, 0) > 0)
    {
        rdb_header += c;
        if (rdb_header.size() >= 2 && rdb_header[rdb_header.size() - 2] == '\r' && rdb_header.back() == '\n')
            break;
    }

    if (!rdb_header.empty() && rdb_header[0] == '$')
    {
        int rdb_size = stoi(rdb_header.substr(1));
        vector<char> rdb_buf(rdb_size);
        int total = 0;
        while (total < rdb_size)
        {
            int n = recv(fd_, rdb_buf.data() + total, rdb_size - total, 0);
            if (n <= 0)
                break;
            total += n;
        }
    }
}

int Replication::connect_to_master()
{
    if (!connect_socket())
        return -1;
    send_ping();
    send_replconf();
    send_psync();
    return fd_;
}
