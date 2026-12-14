/**
 * @file CommandHandler.cpp
 * @brief Implementation of every command. See CommandHandler.h.
 */
#include "common/Socket.h"
#include "server/handler/CommandHandler.h"

#include <cmath>
#include <cctype>
#include <sstream>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <sys/socket.h>

using namespace std;
namespace fs = std::filesystem;

CommandHandler::CommandHandler(DataStore &s, RDB &rdb, string &server_id, bool is_master) : rdb_(rdb), client_fd_(-1), is_master_(is_master), store(s), server_id_(server_id) {}

void CommandHandler::FlushPendingWait() { TryResolvePendingWait(); }

void CommandHandler::SetAOFConfig(const AppendFile &af) { af_ = af; }

void CommandHandler::ReplayAOF()
{
    if (af_.appendonly != "yes" || af_.manifestfile.empty())
        return;

    ifstream manifest(af_.manifestfile);
    if (!manifest.is_open())
        return;

    client_auth_[client_fd_] = "default";

    string line;
    while (getline(manifest, line))
    {
        if (line.find("type i") == string::npos)
            continue;

        stringstream ss(line);
        string token, filename;
        ss >> token >> filename;

        string aof_path = af_.dir + "/" + af_.appenddirname + "/" + filename;
        ifstream aof(aof_path, ios::binary);
        if (!aof.is_open())
            continue;

        string content((istreambuf_iterator<char>(aof)), istreambuf_iterator<char>());
        aof.close();

        size_t pos = 0;
        while (pos < content.size())
        {
            if (content[pos] != '*')
                break;

            size_t eol = content.find("\r\n", pos);
            if (eol == string::npos)
                break;

            int argc = stoi(content.substr(pos + 1, eol - pos - 1));
            size_t cur = eol + 2;
            bool valid = true;

            for (int i = 0; i < argc && valid; i++)
            {
                if (cur >= content.size() || content[cur] != '$')
                {
                    valid = false;
                    break;
                }
                eol = content.find("\r\n", cur);
                if (eol == string::npos)
                {
                    valid = false;
                    break;
                }
                int len = stoi(content.substr(cur + 1, eol - cur - 1));
                cur = eol + 2 + len + 2;
                if (cur > content.size())
                {
                    valid = false;
                    break;
                }
            }

            if (!valid)
                break;

            string cmd = content.substr(pos, cur - pos);
            Process(cmd);
            pos = cur;
        }
    }
    manifest.close();
}
vector<int> CommandHandler::CollectTimedOutClients() { return store.CollectTimedOutClients(); }

void CommandHandler::SetClient(int fd)
{
    client_fd_ = fd;
    if (store.HasNopass("default"))
        client_auth_[fd] = "default";
}

void CommandHandler::AppendToAOF(string input)
{
    ifstream file(af_.manifestfile);
    if (file.is_open())
    {
        string line, aof_file;
        getline(file, line);

        stringstream ss(line);
        getline(ss, aof_file, ' ');
        getline(ss, aof_file, ' ');

        aof_file = af_.dir + "/" + af_.appenddirname + "/" + aof_file;
        ofstream aof(aof_file, ios::app);
        aof.write(input.c_str(), input.size());
        aof.close();
    }

    file.close();
}

void CommandHandler::TryResolvePendingWait()
{
    if (!wait_active_)
        return;

    int count = 0;
    for (auto fd : replica_fds)
        if (replica_ack_offsets.count(fd) && replica_ack_offsets.at(fd) >= wait_target_)
            count++;

    bool timed_out = chrono::steady_clock::now() >= wait_deadline_;
    if (count >= wait_required_ || timed_out)
    {
        SendAll(wait_fd_, ":" + to_string(count) + "\r\n");
        wait_active_ = false;
    }
}

int CommandHandler::GetNextTimeOutMs()
{
    int ms = store.GetNextTimeoutMs();
    if (wait_active_)
    {
        auto now = chrono::steady_clock::now();
        int wms = wait_deadline_ <= now ? 0 : (int)chrono::duration_cast<chrono::milliseconds>(wait_deadline_ - now).count();
        ms = (ms == -1) ? wms : min(ms, wms);
    }

    return ms;
}

void CommandHandler::OnClientDisconnect(int fd)
{
    store.UnblockDisconnectedClient(fd);
    wait_queue.erase(fd);
    client_watch_queue.erase(fd);
    replica_fds.erase(fd);
    replica_ack_offsets.erase(fd);
    client_auth_.erase(fd);
}

void CommandHandler::PropagateToReplicas(const string &input)
{
    master_offset += input.size();
    for (auto fd : replica_fds)
        SendAll(fd, input);
}

string CommandHandler::GetOperation(const string &input)
{
    size_t pos1 = input.find("\r\n");
    if (pos1 == string::npos)
        return "UNKNOWN";
    size_t pos2 = input.find("\r\n", pos1 + 2);
    if (pos2 == string::npos)
        return "UNKNOWN";
    size_t pos3 = input.find("\r\n", pos2 + 2);
    if (pos3 == string::npos)
        return "UNKNOWN";
    // Command names are case-insensitive ("get" == "GET"), so compare in upper case.
    string operation = input.substr(pos2 + 2, pos3 - (pos2 + 2));
    for (char &c : operation)
        c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    return operation;
}

string CommandHandler::BuildXReadResponse(const string &key, const vector<CacheStream *> &entries)
{
    string response = "*1\r\n*2\r\n";
    response += "$" + to_string(key.size()) + "\r\n" + key + "\r\n";
    response += "*" + to_string(entries.size()) + "\r\n";
    for (auto *e : entries)
    {
        response += "*2\r\n";
        response += "$" + to_string(e->id.size()) + "\r\n" + e->id + "\r\n";
        const auto &dm = e->dataMap;
        response += "*" + to_string(dm.size() * 2) + "\r\n";
        for (const auto &kv : dm)
        {
            response += "$" + to_string(kv.first.size()) + "\r\n" + kv.first + "\r\n";
            response += "$" + to_string(kv.second.size()) + "\r\n" + kv.second + "\r\n";
        }
    }
    return response;
}

void CommandHandler::TryWakeBlockedClient(const string &key)
{
    while (true)
    {
        auto [notify_fd, notify_val] = store.NotifyBlockedClient(key);
        if (notify_fd == -1)
            return;
        string response = "*2\r\n";
        response += "$" + to_string(key.size()) + "\r\n" + key + "\r\n";
        response += "$" + to_string(notify_val.size()) + "\r\n" + notify_val + "\r\n";
        if (!SendAll(notify_fd, response))
            return;
    }
}

void CommandHandler::TryWakeBlockedStreamClient(const string &key)
{
    auto notifications = store.DrainBlockedStreamClients(key);
    for (auto &[fd, entries] : notifications)
        SendAll(fd, BuildXReadResponse(key, entries));
}

string CommandHandler::Process(string &input)
{
    if (!skip_offset_)
        offset += input.size();

    string operation = GetOperation(input);
    if (operation != "AUTH" && operation != "QUIT" && client_auth_.find(client_fd_) == client_auth_.end())
    {
        return "-NOAUTH Authentication required.\r\n";
    }

    if (operation == "PING")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        string response = "+PONG\r\n";
        if (pub_sub_map[client_fd_])
            response = "*2\r\n$4\r\npong\r\n$0\r\n\r\n";

        return response;
    }

    else if (operation == "SET")
    {
        if (pub_sub_map[client_fd_])
        {
            string response = "-ERR Can't execute '" + operation + "': only (P|S)SUBSCRIBE / (P|S)UNSUBSCRIBE / PING / QUIT / RESET are allowed in this context\r\n";
            return response;
        }
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string dummy, key, value, ttl, time_type;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();
        getline(ss, dummy, '\n');
        if (getline(ss, value, '\n') && !value.empty() && value.back() == '\r')
            value.pop_back();
        getline(ss, dummy, '\n');
        if (getline(ss, time_type, '\n') && !time_type.empty() && time_type.back() == '\r')
        {
            time_type.pop_back();
            for (auto &c : time_type)
                c = static_cast<unsigned char>(tolower(c));
        }
        getline(ss, dummy, '\n');
        if (getline(ss, ttl, '\n') && !ttl.empty() && ttl.back() == '\r')
            ttl.pop_back();

        if (ttl.size() > 0)
            store.SetString(key, value, time_type == "px" ? stoi(ttl) : stoi(ttl) * 1000);
        else
            store.SetString(key, value, -1);

        PropagateToReplicas(input);
        for (auto &[fd, keys] : client_watch_queue)
        {
            auto it = keys.find(key);
            if (it != keys.end())
                it->second = false;
        }

        AppendToAOF(input);
        return "+OK\r\n";
    }

    else if (operation == "GET")
    {
        if (pub_sub_map[client_fd_])
        {
            string response = "-ERR Can't execute '" + operation + "': only (P|S)SUBSCRIBE / (P|S)UNSUBSCRIBE / PING / QUIT / RESET are allowed in this context\r\n";
            return response;
        }
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string key, dummy;
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        string value = store.GetString(key);
        if (value.size() > 0)
            return "$" + to_string(value.size()) + "\r\n" + value + "\r\n";
        return "$-1\r\n";
    }

    else if (operation == "ECHO")
    {
        if (pub_sub_map[client_fd_])
        {
            string response = "-ERR Can't execute '" + operation + "': only (P|S)SUBSCRIBE / (P|S)UNSUBSCRIBE / PING / QUIT / RESET are allowed in this context\r\n";
            return response;
        }
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        string response = "";
        for (int i = input.size() - 1; i >= 0; i--)
        {
            response = input[i] + response;
            if (input[i] == '$')
                break;
        }

        return response;
    }

    else if (operation == "RPUSH")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        deque<string> items;
        stringstream ss(input);
        string key, value, dummy;
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();
        while (getline(ss, dummy, '\n'))
        {
            if (getline(ss, value, '\n') && !value.empty() && value.back() == '\r')
            {
                value.pop_back();
                items.push_back(value);
            }
        }

        int count = store.SetListBack(key, items);
        TryWakeBlockedClient(key);
        PropagateToReplicas(input);

        AppendToAOF(input);
        char response[64];
        snprintf(response, sizeof(response), ":%d\r\n", count);
        return response;
    }

    else if (operation == "LPUSH")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        deque<string> items;
        stringstream ss(input);
        string key, value, dummy;
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();
        while (getline(ss, dummy, '\n'))
            if (getline(ss, value, '\n') && !value.empty() && value.back() == '\r')
            {
                value.pop_back();
                items.push_back(value);
            }

        int count = store.SetListFront(key, items);
        TryWakeBlockedClient(key);
        PropagateToReplicas(input);

        AppendToAOF(input);
        char response[64];
        snprintf(response, sizeof(response), ":%d\r\n", count);
        return response;
    }

    else if (operation == "LRANGE")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string key, left, right, dummy;
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();
        getline(ss, dummy, '\n');
        if (getline(ss, left, '\n') && !left.empty() && left.back() == '\r')
            left.pop_back();
        getline(ss, dummy, '\n');
        if (getline(ss, right, '\n') && !right.empty() && right.back() == '\r')
            right.pop_back();

        deque<string> items = store.GetList(key, stoi(left), stoi(right));
        string response = "*" + to_string(items.size()) + "\r\n";
        for (string &item : items)
            response += "$" + to_string(item.size()) + "\r\n" + item + "\r\n";

        AppendToAOF(input);
        return response;
    }

    else if (operation == "LLEN")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string key, dummy;
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        AppendToAOF(input);
        return ":" + to_string(store.GetListLength(key)) + "\r\n";
    }

    else if (operation == "LPOP")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string key, dummy, count = "";
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();
        getline(ss, dummy, '\n');
        if (getline(ss, count, '\n') && !count.empty() && count.back() == '\r')
            count.pop_back();

        deque<string> items = store.PopList(key, count.size() > 0 ? stoi(count) : 1);
        if (items.empty())
            return "$-1\r\n";

        PropagateToReplicas(input);
        string response = "";
        if (count.size() > 0)
            response = "*" + to_string(items.size()) + "\r\n";
        for (auto &item : items)
            response += "$" + to_string(item.size()) + "\r\n" + item + "\r\n";

        AppendToAOF(input);
        return response;
    }

    else if (operation == "BLPOP")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string key, dummy, timer;
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();
        getline(ss, dummy, '\n');
        if (getline(ss, timer, '\n') && !timer.empty() && timer.back() == '\r')
            timer.pop_back();

        deque<string> items = store.PopList(key, 1);
        if (!items.empty())
        {
            string response = "*2\r\n";
            response += "$" + to_string(key.size()) + "\r\n" + key + "\r\n";
            response += "$" + to_string(items.front().size()) + "\r\n" + items.front() + "\r\n";
            return response;
        }

        store.BlockClient(key, client_fd_, stod(timer));
        return "";
    }

    else if (operation == "TYPE")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string key, dummy;
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        return "+" + store.GetType(key) + "\r\n";
    }

    else if (operation == "XADD")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string key, dummy, id, datak, datav;
        vector<pair<string, string>> data;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();
        getline(ss, dummy, '\n');
        if (getline(ss, id, '\n') && !id.empty() && id.back() == '\r')
            id.pop_back();

        while (getline(ss, dummy, '\n'))
        {
            if (!getline(ss, datak, '\n'))
                break;
            if (!datak.empty() && datak.back() == '\r')
                datak.pop_back();
            if (!getline(ss, dummy, '\n'))
                break;
            if (!dummy.empty() && dummy.back() == '\r')
                dummy.pop_back();
            if (!getline(ss, datav, '\n'))
                break;
            if (!datav.empty() && datav.back() == '\r')
                datav.pop_back();
            data.push_back({datak, datav});
        }

        id = store.SetStream(key, id, data);
        if (id == "-1")
            return "-ERR The ID specified in XADD must be greater than 0-0\r\n";
        if (id == "-2")
            return "-ERR The ID specified in XADD is equal or smaller than the target stream top item\r\n";
        PropagateToReplicas(input);
        TryWakeBlockedStreamClient(key);
        return "$" + to_string(id.size()) + "\r\n" + id + "\r\n";
    }

    else if (operation == "XRANGE")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string key, left, right, dummy;
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();
        getline(ss, dummy, '\n');
        if (getline(ss, left, '\n') && !left.empty() && left.back() == '\r')
            left.pop_back();
        getline(ss, dummy, '\n');
        if (getline(ss, right, '\n') && !right.empty() && right.back() == '\r')
            right.pop_back();

        vector<CacheStream *> stream = store.GetStreamRange(key, left, right);
        string response = "*" + to_string(stream.size()) + "\r\n";
        for (auto *s : stream)
        {
            response += "*2\r\n";
            response += "$" + to_string(s->id.size()) + "\r\n" + s->id + "\r\n";
            const auto &dm = s->dataMap;
            response += "*" + to_string(dm.size() * 2) + "\r\n";
            for (const auto &it : dm)
            {
                response += "$" + to_string(it.first.size()) + "\r\n" + it.first + "\r\n";
                response += "$" + to_string(it.second.size()) + "\r\n" + it.second + "\r\n";
            }
        }
        return response;
    }

    else if (operation == "XREAD")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string key, type, dummy;
        vector<string> key_value;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, type, '\n') && !type.empty() && type.back() == '\r')
            type.pop_back();
        for (auto &c : type)
            c = tolower(static_cast<unsigned char>(c));

        if (type == "streams")
        {
            while (getline(ss, dummy, '\n'))
                if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
                {
                    key.pop_back();
                    key_value.push_back(key);
                }

            auto stream = store.GetStream(key_value);
            int len = stream.size();
            string response = "*" + to_string(len) + "\r\n";
            for (int i = 0; i < len; i++)
            {
                response += "*2\r\n";
                response += "$" + to_string(key_value[i].size()) + "\r\n" + key_value[i] + "\r\n";
                int streamLen = stream[i].size();
                response += "*" + to_string(streamLen) + "\r\n";
                for (int j = 0; j < streamLen; j++)
                {
                    response += "*2\r\n";
                    response += "$" + to_string(stream[i][j]->id.size()) + "\r\n" + stream[i][j]->id + "\r\n";
                    const auto &dm = stream[i][j]->dataMap;
                    response += "*" + to_string(dm.size() * 2) + "\r\n";
                    for (const auto &it : dm)
                    {
                        response += "$" + to_string(it.first.size()) + "\r\n" + it.first + "\r\n";
                        response += "$" + to_string(it.second.size()) + "\r\n" + it.second + "\r\n";
                    }
                }
            }
            return response;
        }

        if (type == "block")
        {
            string ms_str;
            getline(ss, dummy, '\n');
            if (getline(ss, ms_str, '\n') && !ms_str.empty() && ms_str.back() == '\r')
                ms_str.pop_back();
            getline(ss, dummy, '\n');
            getline(ss, dummy, '\n');
            while (getline(ss, dummy, '\n'))
                if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
                {
                    key.pop_back();
                    key_value.push_back(key);
                }

            long long timeout_ms = stoll(ms_str);
            int num_streams = static_cast<int>(key_value.size()) / 2;

            bool try_immediate = false;
            for (int i = 0; i < num_streams; i++)
                if (key_value[num_streams + i] != "$")
                {
                    try_immediate = true;
                    break;
                }

            if (try_immediate)
            {
                auto stream = store.GetStream(key_value);
                bool has_data = false;
                for (auto &s : stream)
                    if (!s.empty())
                    {
                        has_data = true;
                        break;
                    }
                if (has_data)
                {
                    string response = "*" + to_string(num_streams) + "\r\n";
                    for (int i = 0; i < num_streams; i++)
                    {
                        response += "*2\r\n";
                        response += "$" + to_string(key_value[i].size()) + "\r\n" + key_value[i] + "\r\n";
                        int streamLen = stream[i].size();
                        response += "*" + to_string(streamLen) + "\r\n";
                        for (int j = 0; j < streamLen; j++)
                        {
                            response += "*2\r\n";
                            response += "$" + to_string(stream[i][j]->id.size()) + "\r\n" + stream[i][j]->id + "\r\n";
                            const auto &dm = stream[i][j]->dataMap;
                            response += "*" + to_string(dm.size() * 2) + "\r\n";
                            for (const auto &kv : dm)
                            {
                                response += "$" + to_string(kv.first.size()) + "\r\n" + kv.first + "\r\n";
                                response += "$" + to_string(kv.second.size()) + "\r\n" + kv.second + "\r\n";
                            }
                        }
                    }
                    return response;
                }
            }

            for (int i = 0; i < num_streams; i++)
                store.BlockStreamClient(key_value[i], client_fd_, timeout_ms, key_value[num_streams + i]);
            return "";
        }

        return "";
    }

    else if (operation == "INCR")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string key, dummy;
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        string value = store.IncreaseKey(key);
        if (value != "-1")
        {
            PropagateToReplicas(input);
            for (auto &[fd, keys] : client_watch_queue)
            {
                auto it = keys.find(key);
                if (it != keys.end())
                    it->second = false;
            }

            AppendToAOF(input);
            return ":" + value + "\r\n";
        }

        return "-ERR value is not an integer or out of range\r\n";
    }

    else if (operation == "MULTI")
    {
        if (wait_queue[client_fd_].first)
            return "-ERR MULTI calls can not be nested\r\n";

        wait_queue[client_fd_].first = true;
        return "+OK\r\n";
    }

    else if (operation == "EXEC")
    {
        if (wait_queue[client_fd_].first)
        {
            auto wit = client_watch_queue.find(client_fd_);
            if (wit != client_watch_queue.end())
            {
                for (auto &[key, clean] : wit->second)
                {
                    if (!clean)
                    {
                        client_watch_queue.erase(client_fd_);
                        wait_queue.erase(client_fd_);
                        return "*-1\r\n";
                    }
                }
            }

            wait_queue[client_fd_].first = false;
            queue<string> wq = wait_queue[client_fd_].second;
            string response = "*" + to_string(wq.size()) + "\r\n";
            skip_offset_ = true;
            while (!wq.empty())
            {
                string cmd = wq.front();
                wq.pop();
                response += Process(cmd);
            }
            skip_offset_ = false;

            client_watch_queue.erase(client_fd_);
            wait_queue.erase(client_fd_);
            return response;
        }

        return "-ERR EXEC without MULTI\r\n";
    }

    else if (operation == "DISCARD")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].first = false;
            wait_queue.erase(client_fd_);
            client_watch_queue.erase(client_fd_);
            return "+OK\r\n";
        }

        return "-ERR DISCARD without MULTI\r\n";
    }

    else if (operation == "INFO")
    {
        string body = "# Replication\r\nrole:" + string(is_master_ ? "master" : "slave") + "\r\nconnected_slaves:0\r\nmaster_replid:" + server_id_ + "\r\nmaster_repl_offset:" + to_string(master_offset) + "\r\n";
        return "$" + to_string(body.size()) + "\r\n" + body + "\r\n";
    }

    else if (operation == "REPLCONF")
    {
        stringstream ss(input);
        string type, dummy, value;
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, type, '\n') && !type.empty() && type.back() == '\r')
            type.pop_back();

        for (auto &c : type)
            c = static_cast<unsigned char>(tolower(c));

        if (type == "listening-port")
        {
            replica_fds.insert(client_fd_);
        }
        else if (type == "ack")
        {
            getline(ss, value, '\n');
            if (getline(ss, value, '\n') && !value.empty() && value.back() == '\r')
                value.pop_back();

            replica_ack_offsets[client_fd_] = stoull(value);
            TryResolvePendingWait();
            return "";
        }
        else if (type == "getack")
        {
            string response = "*3\r\n$8\r\nREPLCONF\r\n$3\r\nACK\r\n";
            response += "$" + to_string(to_string(offset - input.size()).size()) + "\r\n" + to_string(offset - input.size()) + "\r\n";
            SendAll(client_fd_, response);
            return "";
        }

        return "+OK\r\n";
    }

    else if (operation == "PSYNC")
    {
        stringstream ss(input);
        string id, dummy, repl_offset;
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, id, '\n') && !id.empty() && id.back() == '\r')
            id.pop_back();
        getline(ss, dummy, '\n');
        if (getline(ss, repl_offset, '\n') && !repl_offset.empty() && repl_offset.back() == '\r')
            repl_offset.pop_back();

        if (id == "?")
        {
            SendAll(client_fd_, "+FULLRESYNC 8371b4fb1155b71f4a04d3e1bc3e18c4a990aeeb 0\r\n");
            string rdb = rdb_.GetEmpty();
            SendAll(client_fd_, "$" + to_string(rdb.size()) + "\r\n" + rdb);
        }

        return "";
    }

    else if (operation == "WAIT")
    {
        stringstream ss(input);
        string dummy, no_of_replica, timeout;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, no_of_replica, '\n') && !no_of_replica.empty() && no_of_replica.back() == '\r')
            no_of_replica.pop_back();

        getline(ss, timeout, '\n');
        if (getline(ss, timeout, '\n') && !timeout.empty() && timeout.back() == '\r')
            timeout.pop_back();

        if (master_offset == 0)
            return ":" + to_string(replica_fds.size()) + "\r\n";

        int timeout_ms = stoi(timeout);
        wait_fd_ = client_fd_;
        wait_target_ = master_offset;
        wait_required_ = stoi(no_of_replica);
        wait_deadline_ = chrono::steady_clock::now() + chrono::milliseconds(timeout_ms);
        wait_active_ = true;

        string getack = "*3\r\n$8\r\nREPLCONF\r\n$6\r\nGETACK\r\n$1\r\n*\r\n";
        for (auto fd : replica_fds)
            SendAll(fd, getack);

        TryResolvePendingWait();
        return "";
    }

    else if (operation == "KEYS")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        vector<string> keys = store.GetKeys();
        string response = "*" + to_string(keys.size()) + "\r\n";
        for (const auto &key : keys)
            response += "$" + to_string(key.size()) + "\r\n" + key + "\r\n";
        return response;
    }

    else if (operation == "CONFIG")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        string dummy, subcommand, key;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, subcommand, '\n') && !subcommand.empty() && subcommand.back() == '\r')
            subcommand.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        for (auto &c : subcommand)
            c = static_cast<unsigned char>(tolower(c));

        string response = "*2\r\n";
        if (subcommand == "get")
        {
            if (key == "dir")
            {
                response += "$3\r\ndir\r\n";
                response += "$" + to_string(af_.dir.size()) + "\r\n" + af_.dir + "\r\n";
            }
            else if (key == "dbfilename")
            {
                response += "$10\r\ndbfilename\r\n";
                response += "$" + to_string(rdb_.GetName().size()) + "\r\n" + rdb_.GetName() + "\r\n";
            }
            else if (key == "appendonly")
            {
                response += "$10\r\nappendonly\r\n";
                response += "$" + to_string(af_.appendonly.size()) + "\r\n" + af_.appendonly + "\r\n";
            }
            else if (key == "appenddirname")
            {
                response += "$13\r\nappenddirname\r\n";
                response += "$" + to_string(af_.appenddirname.size()) + "\r\n" + af_.appenddirname + "\r\n";
            }
            else if (key == "appendfilename")
            {
                response += "$14\r\nappendfilename\r\n";
                response += "$" + to_string(af_.appendfilename.size()) + "\r\n" + af_.appendfilename + "\r\n";
            }
            else if (key == "appendfsync")
            {
                response += "$11\r\nappendfsync\r\n";
                response += "$" + to_string(af_.appendfsync.size()) + "\r\n" + af_.appendfsync + "\r\n";
            }
        }

        return response;
    }

    else if (operation == "SUBSCRIBE")
    {
        pub_sub_map[client_fd_] = true;
        stringstream ss(input);
        string dummy, channel;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, channel, '\n') && !channel.empty() && channel.back() == '\r')
            channel.pop_back();

        int count = store.Subscribe(channel, client_fd_);
        string response = "*3\r\n$9\r\nsubscribe\r\n";
        response += "$" + to_string(channel.size()) + "\r\n" + channel + "\r\n";
        response += ":" + to_string(count) + "\r\n";

        return response;
    }

    else if (operation == "UNSUBSCRIBE")
    {
        stringstream ss(input);
        string dummy, channel;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, channel, '\n') && !channel.empty() && channel.back() == '\r')
            channel.pop_back();

        int count = store.Unsubscribe(channel, client_fd_);
        string response = "*3\r\n$11\r\nunsubscribe\r\n";
        response += "$" + to_string(channel.size()) + "\r\n" + channel + "\r\n";
        response += ":" + to_string(count) + "\r\n";

        return response;
    }

    else if (operation == "QUIT")
    {
        if (pub_sub_map.find(client_fd_) != pub_sub_map.end())
            pub_sub_map[client_fd_] = false;

        return "+OK\r\n";
    }

    else if (operation == "PUBLISH")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        string dummy, channel, message;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, channel, '\n') && !channel.empty() && channel.back() == '\r')
            channel.pop_back();

        getline(ss, message, '\n');
        if (getline(ss, message, '\n') && !message.empty() && message.back() == '\r')
            message.pop_back();

        set<int> subscribers = store.GetSubscribers(channel);
        for (auto it : subscribers)
        {
            string command = "*3\r\n$7\r\nmessage\r\n";
            command += "$" + to_string(channel.size()) + "\r\n" + channel + "\r\n";
            command += "$" + to_string(message.size()) + "\r\n" + message + "\r\n";

            SendAll(it, command);
        }

        string response = ":" + to_string(subscribers.size()) + "\r\n";
        return response;
    }

    else if (operation == "ZADD")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        vector<pair<double, string>> data;
        string dummy, key, value_f, value_s;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        while (getline(ss, dummy, '\n'))
        {
            if (getline(ss, value_f, '\n') && !value_f.empty() && value_f.back() == '\r')
                value_f.pop_back();

            getline(ss, dummy, '\n');
            if (getline(ss, value_s, '\n') && !value_s.empty() && value_s.back() == '\r')
                value_s.pop_back();

            data.push_back({stod(value_f), value_s});
        }

        int count = store.SetSet(key, data);
        string response = ":" + to_string(count) + "\r\n";

        AppendToAOF(input);
        return response;
    }

    else if (operation == "ZRANK")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        vector<pair<double, string>> data;
        string dummy, key, identifier;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, identifier, '\n') && !identifier.empty() && identifier.back() == '\r')
            identifier.pop_back();

        string response = "$-1\r\n";
        int index = store.GetRank(key, identifier);

        if (index < 0)
            return response;
        response = ":" + to_string(index) + "\r\n";

        return response;
    }

    else if (operation == "ZRANGE")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        string dummy, key, l, r;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, l, '\n') && !l.empty() && l.back() == '\r')
            l.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, r, '\n') && !r.empty() && r.back() == '\r')
            r.pop_back();

        vector<string> data = store.GetSetRange(key, stoi(l), stoi(r));
        string response = "*" + to_string(data.size()) + "\r\n";
        for (auto it : data)
            response += "$" + to_string(it.size()) + "\r\n" + it + "\r\n";

        return response;
    }

    else if (operation == "ZCARD")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        string dummy, key;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        int cardinality = store.GetSetSize(key);
        string response = ":" + to_string(cardinality) + "\r\n";

        return response;
    }

    else if (operation == "ZSCORE")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        string dummy, key, value_key;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, value_key, '\n') && !value_key.empty() && value_key.back() == '\r')
            value_key.pop_back();

        double cardinality = store.GetSetScore(key, value_key);
        if (isnan(cardinality))
            return "$-1\r\n";

        char score_buf[64];
        snprintf(score_buf, sizeof(score_buf), "%.17g", cardinality);

        string score_str(score_buf);
        string response = "$" + to_string(score_str.size()) + "\r\n" + score_str + "\r\n";
        return response;
    }

    else if (operation == "ZREM")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        vector<string> data;
        string dummy, key, value_key;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        while (getline(ss, dummy, '\n'))
        {
            if (getline(ss, value_key, '\n') && !value_key.empty() && value_key.back() == '\r')
            {
                value_key.pop_back();
                data.push_back(value_key);
            }
        }

        int count = store.RemoveSet(key, data);
        string response = ":" + to_string(count) + "\r\n";

        AppendToAOF(input);
        return response;
    }

    else if (operation == "GEOADD")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        string dummy, key, member, longitude, latitude;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, longitude, '\n') && !longitude.empty() && longitude.back() == '\r')
            longitude.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, latitude, '\n') && !latitude.empty() && latitude.back() == '\r')
            latitude.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, member, '\n') && !member.empty() && member.back() == '\r')
            member.pop_back();

        string response = "";
        double lon = stod(longitude), lat = stod(latitude);
        if (lon < -180 || lon > 180)
        {
            response = "-ERR invalid longitude, latitude pair " + longitude + "," + latitude + "\r\n";
            return response;
        }
        else if (lat < -85.05112878 || lat > 85.05112878)
        {
            response = "-ERR invalid longitude, latitude pair " + longitude + "," + latitude + "\r\n";
            return response;
        }

        int count = store.SetLocation(key, lat, lon, member);
        response = ":" + to_string(count) + "\r\n";

        AppendToAOF(input);
        return response;
    }

    else if (operation == "GEOPOS")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        string dummy, key, value_key;
        vector<string> cities;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        while (getline(ss, dummy, '\n'))
        {
            if (getline(ss, value_key, '\n') && !value_key.empty() && value_key.back() == '\r')
            {
                value_key.pop_back();
                cities.push_back(value_key);
            }
        }

        string response = "*" + to_string(cities.size()) + "\r\n";
        vector<Location> locations = store.GetLocation(key, cities);
        if (locations.size() == 0)
        {
            for (int i = 0; i < (int)cities.size(); i++)
                response += "*-1\r\n";
        }
        else
        {
            for (auto it : locations)
            {
                if (it.latitude == -1 || it.longitude == -1)
                {
                    response += "*-1\r\n";
                }
                else
                {
                    char coordinate[64];

                    snprintf(coordinate, sizeof(coordinate), "%.17g", it.longitude);
                    string longitude(coordinate);
                    response += "*2\r\n$" + to_string(longitude.size()) + "\r\n" + longitude + "\r\n";

                    snprintf(coordinate, sizeof(coordinate), "%.17g", it.latitude);
                    string latitude(coordinate);
                    response += "$" + to_string(latitude.size()) + "\r\n" + latitude + "\r\n";
                }
            }
        }

        return response;
    }

    else if (operation == "GEODIST")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        string dummy, key, city1, city2;
        vector<string> cities;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, city1, '\n') && !city1.empty() && city1.back() == '\r')
            city1.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, city2, '\n') && !city2.empty() && city2.back() == '\r')
            city2.pop_back();

        double distance = store.GetDistance(key, city1, city2);
        string response = "$" + to_string(to_string(distance).size()) + "\r\n" + to_string(distance) + "\r\n";

        return response;
    }

    else if (operation == "GEOSEARCH")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }
        stringstream ss(input);
        string dummy, key, method, lat, lon, measure, radius, unit;

        string response = "";
        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, method, '\n') && !method.empty() && method.back() == '\r')
        {
            method.pop_back();
            for (auto &c : method)
                c = static_cast<unsigned char>(toupper(c));
            if (method == "FROMLONLAT")
            {
                getline(ss, dummy, '\n');
                if (getline(ss, lon, '\n') && !lon.empty() && lon.back() == '\r')
                    lon.pop_back();

                getline(ss, dummy, '\n');
                if (getline(ss, lat, '\n') && !lat.empty() && lat.back() == '\r')
                    lat.pop_back();

                getline(ss, dummy, '\n');
                if (getline(ss, measure, '\n') && !measure.empty() && measure.back() == '\r')
                {
                    measure.pop_back();
                    for (auto &c : measure)
                        c = static_cast<unsigned char>(toupper(c));
                    if (measure == "BYRADIUS")
                    {
                        getline(ss, dummy, '\n');
                        if (getline(ss, radius, '\n') && !radius.empty() && radius.back() == '\r')
                            radius.pop_back();

                        getline(ss, dummy, '\n');
                        if (getline(ss, unit, '\n') && !unit.empty() && unit.back() == '\r')
                            unit.pop_back();

                        vector<string> locations = store.GetLocationSearch(key, lat, lon, radius, unit);
                        response = "*" + to_string(locations.size()) + "\r\n";
                        for (auto it : locations)
                            response += "$" + to_string(it.size()) + "\r\n" + it + "\r\n";

                        return response;
                    }
                }
            }
        }
    }

    else if (operation == "ACL")
    {
        stringstream ss(input);
        string dummy, command, username, data;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, command, '\n') && !command.empty() && command.back() == '\r')
            command.pop_back();

        string response = "";
        if (command == "WHOAMI")
        {
            string user = client_auth_[client_fd_];
            return "$" + to_string(user.size()) + "\r\n" + user + "\r\n";
        }
        else if (command == "GETUSER")
        {
            getline(ss, dummy, '\n');
            if (getline(ss, username, '\n') && !username.empty() && username.back() == '\r')
                username.pop_back();

            UserData *info = store.GetUserDetails(username);
            response = "*4\r\n$5\r\nflags\r\n*" + to_string(info->flags.size()) + "\r\n";
            for (auto it : info->flags)
                response += "$" + to_string(it.size()) + "\r\n" + it + "\r\n";

            response += "$9\r\npasswords\r\n*";
            if (info->passwords.size() > 0)
            {
                response += "1\r\n";
                response += "$" + to_string(info->passwords.size()) + "\r\n" + info->passwords + "\r\n";
            }
            else
            {
                response += "0\r\n";
            }
        }
        else if (command == "SETUSER")
        {
            getline(ss, dummy, '\n');
            if (getline(ss, username, '\n') && !username.empty() && username.back() == '\r')
                username.pop_back();

            getline(ss, dummy, '\n');
            if (getline(ss, data, '\n') && !data.empty() && data.back() == '\r')
                data.pop_back();

            if (data[0] == '>')
            {
                data = data.substr(1);
                store.SetUserPassword(username, data);
            }

            response = "+OK\r\n";
        }

        return response;
    }

    else if (operation == "AUTH")
    {
        stringstream ss(input);
        string dummy, username, password;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, username, '\n') && !username.empty() && username.back() == '\r')
            username.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, password, '\n') && !password.empty() && password.back() == '\r')
            password.pop_back();

        bool isValid = store.AuthenticateUser(username, password);
        if (isValid)
        {
            client_auth_[client_fd_] = username;
            return "+OK\r\n";
        }

        return "-WRONGPASS invalid username-password pair or user is disabled.\r\n";
    }

    else if (operation == "WATCH")
    {
        if (wait_queue[client_fd_].first)
        {
            string response = "-ERR WATCH inside MULTI is not allowed\r\n";
            return response;
        }

        stringstream ss(input);
        string dummy, key;

        for (int i = 0; i < 3; i++)
            getline(ss, dummy, '\n');
        while (getline(ss, dummy, '\n'))
        {
            if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            {
                key.pop_back();
                client_watch_queue[client_fd_][key] = true;
            }
        }

        return "+OK\r\n";
    }

    else if (operation == "UNWATCH")
    {
        client_watch_queue.erase(client_fd_);
        return "+OK\r\n";
    }

    else if (operation == "CONFIG")
    {
        stringstream ss(input);
        string dummy, operation, property;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, operation, '\n') && !operation.empty() && operation.back() == '\r')
            operation.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, property, '\n') && !property.empty() && property.back() == '\r')
            property.pop_back();

        string response = "*2\r\n";
        if (operation == "GET")
        {
            if (property == "dir")
            {
                response += "$3\r\ndir\r\n";
                response += "$" + to_string(af_.dir.size()) + "\r\n" + af_.dir + "\r\n";
            }
            else if (property == "appendonly")
            {
                response += "$10\r\nappendonly\r\n";
                response += "$" + to_string(af_.appendonly.size()) + "\r\n" + af_.appendonly + "\r\n";
            }
            else if (property == "appenddirname")
            {
                response += "$13\r\appenddirname\r\n";
                response += "$" + to_string(af_.appenddirname.size()) + "\r\n" + af_.appenddirname + "\r\n";
            }
            else if (property == "appendfilename")
            {
                response += "$14\r\nappendfilename\r\n";
                response += "$" + to_string(af_.appendfilename.size()) + "\r\n" + af_.appendfilename + "\r\n";
            }
            else if (property == "appendfsync")
            {
                response += "$11\r\appendfsync\r\n";
                response += "$" + to_string(af_.appendfsync.size()) + "\r\n" + af_.appendfsync + "\r\n";
            }
        }

        return response;
    }

    else if (operation == "SETBIT")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string dummy, key, offset, flag;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, offset, '\n') && !offset.empty() && offset.back() == '\r')
            offset.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, flag, '\n') && !flag.empty() && flag.back() == '\r')
            flag.pop_back();

        if (input.rfind("*4\r\n", 0) != 0)
            return "-ERR wrong number of arguments for 'setbit' command\r\n";

        // Offset must be an integer in [0, 2^32 - 1] (Redis caps strings at 512 MB).
        bool offset_ok = !offset.empty() && offset.size() <= 10 && all_of(offset.begin(), offset.end(), [](unsigned char c)
                                                                          { return isdigit(c); });
        uint64_t bit_offset = offset_ok ? stoull(offset) : 0;
        if (!offset_ok || bit_offset > 4294967295ULL)
            return "-ERR bit offset is not an integer or out of range\r\n";

        if (flag != "0" && flag != "1")
            return "-ERR bit is not an integer or out of range\r\n";

        string type = store.GetType(key);
        if (type != "string" && type != "none")
            return "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n";

        bool old = store.SetBitMap(key, bit_offset, flag == "1");

        PropagateToReplicas(input);
        for (auto &[fd, keys] : client_watch_queue)
        {
            auto it = keys.find(key);
            if (it != keys.end())
                it->second = false;
        }
        AppendToAOF(input);

        return old ? ":1\r\n" : ":0\r\n";
    }

    else if (operation == "GETBIT")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string dummy, key, offset;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        getline(ss, dummy, '\n');
        if (getline(ss, offset, '\n') && !offset.empty() && offset.back() == '\r')
            offset.pop_back();

        if (input.rfind("*3\r\n", 0) != 0)
            return "-ERR wrong number of arguments for 'getbit' command\r\n";

        bool offset_ok = !offset.empty() && offset.size() <= 10 && all_of(offset.begin(), offset.end(), [](unsigned char c)
                                                                          { return isdigit(c); });
        uint64_t bit_offset = offset_ok ? stoull(offset) : 0;
        if (!offset_ok || bit_offset > 4294967295ULL)
            return "-ERR bit offset is not an integer or out of range\r\n";

        string type = store.GetType(key);
        if (type != "string" && type != "none")
            return "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n";

        bool val = store.GetBitMap(key, bit_offset);
        return val ? ":1\r\n" : ":0\r\n";
    }

    else if (operation == "STRLEN")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        stringstream ss(input);
        string dummy, key;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        if (input.rfind("*2\r\n", 0) != 0)
            return "-ERR wrong number of arguments for 'strlen' command\r\n";

        string type = store.GetType(key);
        if (type != "string" && type != "none")
            return "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n";

        int len = store.GetStringLen(key);
        return ":" + to_string(len) + "\r\n";
    }

    else if (operation == "BITCOUNT")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        bool has_range = input.rfind("*4\r\n", 0) == 0;
        if (!has_range && input.rfind("*2\r\n", 0) != 0)
            return "-ERR syntax error\r\n";

        stringstream ss(input);
        string dummy, key, start, end;

        for (int i = 0; i < 4; i++)
            getline(ss, dummy, '\n');
        if (getline(ss, key, '\n') && !key.empty() && key.back() == '\r')
            key.pop_back();

        uint64_t start_byte = 0, end_byte = UINT64_MAX; // no range = whole string
        if (has_range)
        {
            getline(ss, dummy, '\n');
            if (getline(ss, start, '\n') && !start.empty() && start.back() == '\r')
                start.pop_back();
            getline(ss, dummy, '\n');
            if (getline(ss, end, '\n') && !end.empty() && end.back() == '\r')
                end.pop_back();

            // Only non-negative indexes are supported (no negative or BYTE/BIT forms).
            auto is_index = [](const string &s)
            {
                return !s.empty() && s.size() <= 18 && all_of(s.begin(), s.end(), [](unsigned char c)
                                                              { return isdigit(c); });
            };
            if (!is_index(start) || !is_index(end))
                return "-ERR value is not an integer or out of range\r\n";

            start_byte = stoull(start);
            end_byte = stoull(end);
        }

        string type = store.GetType(key);
        if (type != "string" && type != "none")
            return "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n";

        long long count = store.GetBitCount(key, start_byte, end_byte);
        return ":" + to_string(count) + "\r\n";
    }

    else if (operation == "BITOP")
    {
        if (wait_queue[client_fd_].first)
        {
            wait_queue[client_fd_].second.push(input);
            return "+QUEUED\r\n";
        }

        // Read every argument: BITOP <op> <dest> <key> [key ...]
        stringstream ss(input);
        string line;
        vector<string> args;
        getline(ss, line, '\n'); // "*<argc>"
        while (getline(ss, line, '\n')) // "$<len>"
        {
            string arg;
            if (!getline(ss, arg, '\n'))
                break;
            if (!arg.empty() && arg.back() == '\r')
                arg.pop_back();
            args.push_back(arg);
        }

        // args[0] is "BITOP" itself, so at least op, dest and one key are needed.
        if (args.size() < 4)
            return "-ERR wrong number of arguments for 'bitop' command\r\n";

        string op = args[1];
        for (char &c : op)
            c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        if (op != "AND" && op != "OR" && op != "XOR" && op != "NOT")
            return "-ERR syntax error\r\n";

        string dest = args[2];
        vector<string> keys(args.begin() + 3, args.end());
        if (op == "NOT" && keys.size() != 1)
            return "-ERR BITOP NOT must be called with a single source key.\r\n";

        for (const string &key : keys)
        {
            string type = store.GetType(key);
            if (type != "string" && type != "none")
                return "-WRONGTYPE Operation against a key holding the wrong kind of value\r\n";
        }

        long long byte_count = store.BitOperation(dest, op, keys);

        // BITOP writes dest, so treat it like any other write.
        PropagateToReplicas(input);
        for (auto &[fd, watched] : client_watch_queue)
        {
            auto it = watched.find(dest);
            if (it != watched.end())
                it->second = false;
        }
        AppendToAOF(input);

        return ":" + to_string(byte_count) + "\r\n";
    }

    return "-ERR unknown command\r\n";
}
