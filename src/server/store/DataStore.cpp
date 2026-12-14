/**
 * @file DataStore.cpp
 * @brief In-memory storage implementation. See DataStore.h.
 */
#include <set>
#include <cmath>
#include <cctype>
#include <chrono>
#include <iterator>
#include <iostream>
#include <algorithm>

#include "server/utils/Geo.h"
#include "server/utils/SHA.h"
#include "server/store/DataStore.h"

using namespace std;

DataStore::~DataStore()
{
    for (auto &[k, v] : Storage)
        delete v;
    for (auto &[k, v] : ListStorage)
        delete v;
    for (auto &[k, v] : SetStorage)
        delete v;
    for (auto &[k, v] : UserStorage)
        delete v;
    for (auto &[k, vec] : StreamStorage)
        for (auto *p : vec)
            delete p;
}

DataStore::DataStore(RDB &rdb) : rdb_(rdb)
{
    LoadFromRDB();
    if (UserStorage.find("default") == UserStorage.end())
    {
        UserStorage["default"] = new UserData();
        UserStorage["default"]->flags.insert("nopass");
    }
}

void DataStore::LoadFromRDB()
{
    auto now_ms = chrono::duration_cast<chrono::milliseconds>(chrono::system_clock::now().time_since_epoch()).count();
    for (const auto &entry : rdb_.Parse())
    {
        if (entry.has_expiry && entry.expiry_ms <= now_ms)
            continue;

        int ttl_ms = entry.has_expiry ? static_cast<int>(entry.expiry_ms - now_ms) : -1;
        string key = entry.key;
        string value = entry.value;
        SetString(key, value, ttl_ms);
    }
}

vector<string> DataStore::GetKeys()
{
    vector<string> keys;
    auto now = chrono::system_clock::now();
    for (auto &[key, item] : Storage)
        if (!item->has_expiry || now <= item->expiry_time)
            keys.push_back(key);

    return keys;
}

pair<string, string> DataStore::GetSplit(const string &str)
{
    size_t pos = str.find('-');
    return {str.substr(0, pos), str.substr(pos + 1)};
}

set<int> DataStore::GetSubscribers(const string &channel)
{
    return ChannelSubscribers[channel];
}

bool DataStore::CompareID(const string &first, const string &second)
{
    size_t pos1 = first.find('-');
    string t1 = first.substr(0, pos1);
    string s1 = first.substr(pos1 + 1);

    size_t pos2 = second.find('-');
    string t2 = second.substr(0, pos2);
    string s2 = second.substr(pos2 + 1);

    if (t1 == t2)
        return s1 < s2;
    return t1 < t2;
}

void DataStore::SetString(string &key, string &value, int ttl_ms)
{
    if (Storage.find(key) != Storage.end())
        delete Storage[key];

    CacheString *item = new CacheString();
    item->value = value;
    if (ttl_ms != -1)
        item->has_expiry = true;
    item->expiry_time = chrono::system_clock::now() + chrono::milliseconds(ttl_ms);
    Storage[key] = item;
}

string DataStore::GetString(string key)
{
    if (Storage.find(key) != Storage.end())
    {
        CacheString *item = Storage[key];
        if (item->has_expiry && chrono::system_clock::now() > item->expiry_time)
        {
            delete item;
            Storage.erase(key);
            return "";
        }

        return item->value;
    }

    return "";
}

int DataStore::SetListBack(string key, deque<string> &items)
{
    if (items.empty())
        return GetListLength(key);
    for (auto it : items)
    {
        if (ListStorage.find(key) == ListStorage.end())
            ListStorage[key] = new CacheList();
        ListStorage[key]->count++;
        ListStorage[key]->items.push_back(it);
    }
    return ListStorage[key]->count;
}

int DataStore::SetListFront(string key, deque<string> &items)
{
    if (items.empty())
        return GetListLength(key);
    for (auto it : items)
    {
        if (ListStorage.find(key) == ListStorage.end())
            ListStorage[key] = new CacheList();
        ListStorage[key]->count++;
        ListStorage[key]->items.push_front(it);
    }
    return ListStorage[key]->count;
}

deque<string> DataStore::GetList(string key, int l, int r)
{
    if (ListStorage.find(key) == ListStorage.end())
        return {};

    deque<string> ans;
    CacheList *item = ListStorage[key];

    if (l >= 0)
    {
        if (l >= item->count)
            l = item->count - 1;
    }
    else
    {
        if (abs(l) > item->count)
            l = -1 * item->count;
        l = l + item->count;
    }

    if (r >= 0)
    {
        if (r >= item->count)
            r = item->count - 1;
    }
    else
    {
        if (abs(r) > item->count)
            r = -1 * item->count;
        r = r + item->count;
    }

    if (l < 0 || r < 0 || l > r)
        return {};

    for (int i = l; i <= r; i++)
        ans.push_back(item->items[i]);
    return ans;
}

int DataStore::GetListLength(string key)
{
    if (ListStorage.find(key) == ListStorage.end())
        return 0;
    return ListStorage[key]->count;
}

deque<string> DataStore::PopList(string key, int count)
{
    if (ListStorage.find(key) == ListStorage.end())
        return {};
    if (ListStorage[key]->count == 0)
        return {};
    if (ListStorage[key]->count < count)
        count = ListStorage[key]->count;

    deque<string> items;
    while (count--)
    {
        string item = ListStorage[key]->items.front();
        ListStorage[key]->items.pop_front();
        ListStorage[key]->count--;
        items.push_back(item);
    }
    return items;
}

string DataStore::GetType(string key)
{
    if (Storage.find(key) != Storage.end())
        return "string";
    if (ListStorage.find(key) != ListStorage.end())
        return "list";
    if (StreamStorage.find(key) != StreamStorage.end())
        return "stream";
    return "none";
}

string DataStore::SetStream(string key, string id, vector<pair<string, string>> &data)
{
    if (id == "*")
    {
        auto now = chrono::system_clock::now();
        string ms = to_string(chrono::duration_cast<chrono::milliseconds>(now.time_since_epoch()).count());

        CacheStream *cs = new CacheStream();
        for (auto it : data)
            cs->dataMap[it.first] = it.second;

        if (StreamStorage.find(key) == StreamStorage.end() || StreamStorage[key].empty())
        {
            cs->id = ms + "-0";
        }
        else
        {
            bool found = false;
            for (auto it = StreamStorage[key].rbegin(); it != StreamStorage[key].rend(); ++it)
            {
                auto old_id = GetSplit((*it)->id);
                if (old_id.first == ms)
                {
                    cs->id = old_id.first + "-" + to_string(stoi(old_id.second) + 1);
                    found = true;
                    break;
                }
            }
            if (!found)
                cs->id = ms + "-0";
        }
        StreamStorage[key].push_back(cs);
        return cs->id;
    }

    auto time_id = GetSplit(id);
    if (time_id.first == "0" && time_id.second == "0")
        return "-1";

    if (time_id.second == "*")
    {
        CacheStream *cs = new CacheStream();
        for (auto it : data)
            cs->dataMap[it.first] = it.second;

        if (StreamStorage.find(key) == StreamStorage.end() || StreamStorage[key].empty())
        {
            cs->id = time_id.first + (time_id.first == "0" ? "-1" : "-0");
        }
        else
        {
            bool found = false;
            for (auto it = StreamStorage[key].rbegin(); it != StreamStorage[key].rend(); ++it)
            {
                auto old_id = GetSplit((*it)->id);
                if (old_id.first == time_id.first)
                {
                    cs->id = old_id.first + "-" + to_string(stoi(old_id.second) + 1);
                    found = true;
                    break;
                }
            }
            if (!found)
                cs->id = time_id.first + (time_id.first == "0" ? "-1" : "-0");
        }
        StreamStorage[key].push_back(cs);
        return cs->id;
    }

    if (StreamStorage.find(key) == StreamStorage.end() || StreamStorage[key].empty())
    {
        CacheStream *cs = new CacheStream();
        cs->id = id;
        for (auto it : data)
            cs->dataMap[it.first] = it.second;
        StreamStorage[key].push_back(cs);
    }
    else
    {
        if (!CompareID(StreamStorage[key].back()->id, id))
            return "-2";
        CacheStream *cs = new CacheStream();
        cs->id = id;
        for (auto it : data)
            cs->dataMap[it.first] = it.second;
        StreamStorage[key].push_back(cs);
    }
    return id;
}

vector<CacheStream *> DataStore::GetStreamRange(string key, string left, string right)
{
    vector<CacheStream *> ans;
    if (StreamStorage.find(key) == StreamStorage.end())
        return ans;

    const auto &vec = StreamStorage[key];
    const size_t n = vec.size();
    if (n == 0)
        return ans;

    auto idStartsWith = [](const string &id, const string &prefix)
    {
        if (id == prefix)
            return true;
        return id.size() > prefix.size() &&
               id.compare(0, prefix.size(), prefix) == 0 &&
               id[prefix.size()] == '-';
    };

    size_t start = static_cast<size_t>(-1);
    if (left == "-")
        start = 0;
    else
        for (size_t i = 0; i < n; ++i)
            if (idStartsWith(vec[i]->id, left))
            {
                start = i;
                break;
            }

    size_t end = static_cast<size_t>(-1);
    if (right == "+")
        end = n - 1;
    else
        for (int i = static_cast<int>(n) - 1; i >= 0; --i)
            if (idStartsWith(vec[static_cast<size_t>(i)]->id, right))
            {
                end = static_cast<size_t>(i);
                break;
            }

    if (start == static_cast<size_t>(-1) || end == static_cast<size_t>(-1) || start > end)
        return ans;

    for (size_t pos = start; pos <= end; ++pos)
        ans.push_back(vec[pos]);
    return ans;
}

vector<vector<CacheStream *>> DataStore::GetStream(vector<string> &key_value)
{
    int len = key_value.size();
    vector<vector<CacheStream *>> ans;
    for (int i = 0; i < len / 2; i++)
    {
        vector<CacheStream *> stream;
        string key = key_value[i], id = key_value[(len / 2) + i];
        if (StreamStorage.find(key) == StreamStorage.end() || StreamStorage[key].empty())
        {
            ans.push_back(stream);
            continue;
        }
        const auto &vec = StreamStorage[key];
        for (int j = static_cast<int>(vec.size()) - 1; j >= 0; j--)
        {
            if (CompareID(id, vec[j]->id))
                stream.insert(stream.begin(), vec[j]);
            else
                break;
        }
        ans.push_back(stream);
    }
    return ans;
}

string DataStore::IncreaseKey(string &key)
{
    if (Storage.find(key) == Storage.end())
    {
        string value = "1";
        SetString(key, value, -1);
        return "1";
    }
    const string &v = Storage[key]->value;
    bool valid = !v.empty() &&
                 (v[0] == '-' ? v.size() > 1 && all_of(v.begin() + 1, v.end(), ::isdigit)
                              : all_of(v.begin(), v.end(), ::isdigit));
    if (valid)
    {
        Storage[key]->value = to_string(stoll(v) + 1);
        return Storage[key]->value;
    }
    return "-1";
}

void DataStore::BlockStreamClient(const string &key, int fd, long long timeout_ms, const string &last_id)
{
    lock_guard<mutex> lock(blocked_mutex);
    BlockedStreamClient bc;
    bc.fd = fd;
    bc.has_timeout = (timeout_ms > 0);
    if (bc.has_timeout)
        bc.expiry = Clock::now() + chrono::milliseconds(timeout_ms);
    if (last_id == "$")
    {
        if (StreamStorage.find(key) != StreamStorage.end() && !StreamStorage[key].empty())
            bc.last_id = StreamStorage[key].back()->id;
        else
            bc.last_id = "0-0";
    }
    else
        bc.last_id = last_id;
    BlockedStreamClients[key].push_back(bc);
}

vector<pair<int, vector<CacheStream *>>> DataStore::DrainBlockedStreamClients(const string &key)
{
    lock_guard<mutex> lock(blocked_mutex);
    vector<pair<int, vector<CacheStream *>>> result;
    auto it = BlockedStreamClients.find(key);
    if (it == BlockedStreamClients.end() || it->second.empty())
        return result;

    auto &q = it->second;
    for (auto qit = q.begin(); qit != q.end();)
    {
        if (qit->has_timeout && Clock::now() > qit->expiry)
        {
            qit = q.erase(qit);
            continue;
        }
        vector<CacheStream *> entries;
        if (StreamStorage.find(key) != StreamStorage.end())
            for (auto &entry : StreamStorage[key])
                if (entry->id > qit->last_id)
                    entries.push_back(entry);
        if (!entries.empty())
        {
            result.push_back({qit->fd, entries});
            qit = q.erase(qit);
        }
        else
            ++qit;
    }
    if (q.empty())
        BlockedStreamClients.erase(it);
    return result;
}

void DataStore::BlockClient(const string &key, int fd, double timeout_s)
{
    lock_guard<mutex> lock(blocked_mutex);
    BlockedClient bc;
    bc.fd = fd;
    bc.has_timeout = (timeout_s > 0.0);
    if (bc.has_timeout)
    {
        long long ms = llround(timeout_s * 1000.0);
        if (ms < 1)
            ms = 1;
        bc.expiry = Clock::now() + chrono::milliseconds(ms);
    }
    BlockedClients[key].push_back(bc);
}

void DataStore::UnblockDisconnectedClient(int fd)
{
    lock_guard<mutex> lock(blocked_mutex);
    for (auto it = BlockedClients.begin(); it != BlockedClients.end();)
    {
        auto &q = it->second;
        for (auto qit = q.begin(); qit != q.end();)
            qit = (qit->fd == fd) ? q.erase(qit) : next(qit);
        it = q.empty() ? BlockedClients.erase(it) : next(it);
    }
    for (auto it = BlockedStreamClients.begin(); it != BlockedStreamClients.end();)
    {
        auto &q = it->second;
        for (auto qit = q.begin(); qit != q.end();)
            qit = (qit->fd == fd) ? q.erase(qit) : next(qit);
        it = q.empty() ? BlockedStreamClients.erase(it) : next(it);
    }
}

pair<int, string> DataStore::NotifyBlockedClient(const string &key)
{
    lock_guard<mutex> lock(blocked_mutex);
    auto it = BlockedClients.find(key);
    if (it == BlockedClients.end() || it->second.empty())
        return {-1, ""};

    auto &q = it->second;
    while (!q.empty())
    {
        BlockedClient bc = q.front();
        q.pop_front();
        if (bc.has_timeout && Clock::now() > bc.expiry)
            continue;
        auto items = PopList(key, 1);
        if (items.empty())
            return {-1, ""};
        return {bc.fd, items.front()};
    }
    return {-1, ""};
}

int DataStore::GetNextTimeoutMs()
{
    lock_guard<mutex> lock(blocked_mutex);
    int min_ms = -1;
    auto check = [&](bool has_timeout, TimePoint expiry)
    {
        if (!has_timeout)
            return;
        auto now = Clock::now();
        if (expiry <= now)
        {
            min_ms = 0;
            return;
        }
        int ms = chrono::duration_cast<chrono::milliseconds>(expiry - now).count();
        if (min_ms == -1 || ms < min_ms)
            min_ms = ms;
    };
    for (auto &[key, q] : BlockedClients)
        for (auto &bc : q)
            check(bc.has_timeout, bc.expiry);
    for (auto &[key, q] : BlockedStreamClients)
        for (auto &bc : q)
            check(bc.has_timeout, bc.expiry);
    return min_ms;
}

vector<int> DataStore::CollectTimedOutClients()
{
    lock_guard<mutex> lock(blocked_mutex);
    vector<int> result;
    auto collect = [&](auto &map)
    {
        for (auto mit = map.begin(); mit != map.end();)
        {
            auto &q = mit->second;
            for (auto it = q.begin(); it != q.end();)
            {
                if (it->has_timeout && Clock::now() > it->expiry)
                {
                    result.push_back(it->fd);
                    it = q.erase(it);
                }
                else
                    ++it;
            }
            mit = q.empty() ? map.erase(mit) : next(mit);
        }
    };

    collect(BlockedClients);
    collect(BlockedStreamClients);
    return result;
}

int DataStore::Subscribe(const string &channel, int client_fd)
{
    ClientChannels[client_fd].insert(channel);
    ChannelSubscribers[channel].insert(client_fd);
    return ClientChannels[client_fd].size();
}

int DataStore::Unsubscribe(const string &channel, int client_fd)
{
    ClientChannels[client_fd].erase(channel);
    ChannelSubscribers[channel].erase(client_fd);
    return ClientChannels[client_fd].size();
}

int DataStore::SetSet(string key, vector<pair<double, string>> &items)
{
    if (SetStorage.find(key) == SetStorage.end())
        SetStorage[key] = new CacheSet();

    int ans = 0;
    CacheSet *st = SetStorage[key];
    for (auto it : items)
    {
        if (st->data_map.find(it.second) != st->data_map.end())
            st->items.erase({st->data_map[it.second], it.second});
        else
            ans++;

        st->items.insert(it);
        st->data_map[it.second] = it.first;
    }

    return ans;
}

int DataStore::RemoveSet(string key, vector<string> &items)
{
    int ans = 0;
    if (SetStorage.find(key) == SetStorage.end())
        return ans;

    CacheSet *st = SetStorage[key];
    for (auto it : items)
    {
        if (st->data_map.find(it) != st->data_map.end())
        {
            st->items.erase({st->data_map[it], it});
            st->data_map.erase(it);
            ans++;
        }
    }

    return ans;
}

int DataStore::GetRank(string key, string indentifier)
{
    if (SetStorage.find(key) == SetStorage.end())
        return -1;

    CacheSet *st = SetStorage[key];
    if (st->data_map.find(indentifier) == st->data_map.end())
        return -1;

    auto it = st->items.find({st->data_map[indentifier], indentifier});

    if (it == st->items.end())
        return -1;
    return distance(st->items.begin(), it);
}

vector<string> DataStore::GetSetRange(string key, int l, int r)
{
    if (SetStorage.find(key) == SetStorage.end())
        return {};

    if (l < 0)
        l = SetStorage[key]->items.size() + l;
    if (r < 0)
        r = SetStorage[key]->items.size() + r;

    l = max(l, 0);
    r = min(r, (int)SetStorage[key]->items.size() - 1);
    if (l > r)
        return {};

    vector<string> ans;
    set<pair<double, string>> st = SetStorage[key]->items;

    auto start = next(st.begin(), l);
    auto end = next(start, (r - l) + 1);
    for (auto it = start; it != end; it++)
        ans.push_back(it->second);

    return ans;
}

int DataStore::GetSetSize(std::string key)
{
    if (SetStorage.find(key) == SetStorage.end())
        return 0;

    return SetStorage[key]->items.size();
}

double DataStore::GetSetScore(std::string key, std::string value_key)
{
    if (SetStorage.find(key) == SetStorage.end())
        return NAN;
    if (SetStorage[key]->data_map.find(value_key) == SetStorage[key]->data_map.end())
        return NAN;

    return SetStorage[key]->data_map[value_key];
}

int DataStore::SetLocation(string key, double latitude, double longitude, string name)
{
    uint64_t score = EncodeLocation(latitude, longitude);
    vector<pair<double, string>> items = {{score, name}};
    return SetSet(key, items);
}

uint64_t DataStore::EncodeLocation(double latitude, double longitude)
{
    double normalized_latitude = pow(2, 26) * (latitude - MIN_LATITUDE) / LATITUDE_RANGE;
    double normalized_longitude = pow(2, 26) * (longitude - MIN_LONGITUDE) / LONGITUDE_RANGE;

    uint32_t lat_int = static_cast<uint32_t>(normalized_latitude);
    uint32_t lon_int = static_cast<uint32_t>(normalized_longitude);

    return Interleave(lat_int, lon_int);
}

Location DataStore::DecodeLocation(uint64_t code)
{
    uint64_t y = code >> 1;
    uint64_t x = code;

    uint32_t grid_latitude_number = Compact_Int64_To_Int32(x);
    uint32_t grid_longitude_number = Compact_Int64_To_Int32(y);

    return Convert_Grid_Numbers_To_Coordinates(grid_latitude_number, grid_longitude_number);
}

vector<Location> DataStore::GetLocation(string key, vector<string> &cities)
{
    vector<Location> ans;
    if (SetStorage.find(key) == SetStorage.end())
        return ans;

    for (int i = 0; i < (int)cities.size(); i++)
    {
        if (SetStorage[key]->data_map.find(cities[i]) == SetStorage[key]->data_map.end())
        {
            ans.push_back({-1, -1});
        }
        else
        {
            uint64_t value = SetStorage[key]->data_map[cities[i]];
            ans.push_back(DecodeLocation(value));
        }
    }

    return ans;
}

double DataStore::GetDistance(string key, string city1, string city2)
{
    if (SetStorage.find(key) == SetStorage.end())
        return -1;
    if (SetStorage[key]->data_map.find(city1) == SetStorage[key]->data_map.end())
        return -1;
    if (SetStorage[key]->data_map.find(city2) == SetStorage[key]->data_map.end())
        return -1;

    Location loc1 = DecodeLocation(SetStorage[key]->data_map[city1]);
    Location loc2 = DecodeLocation(SetStorage[key]->data_map[city2]);

    double distance = HaversineDistance(loc1, loc2);
    return distance;
}

vector<string> DataStore::GetLocationSearch(string key, string lat, string lon, string radius, string unit)
{
    vector<string> ans;
    Location center = Location({stod(lat), stod(lon)});
    if (SetStorage.find(key) == SetStorage.end())
        return ans;

    double r = stod(radius);
    if (unit == "km")
        r = r * 1000;
    if (unit == "mi")
        r = r * 1609.34;

    for (auto it : SetStorage[key]->data_map)
    {
        Location loc = DecodeLocation(it.second);
        double distance = HaversineDistance(center, loc);

        if (distance <= r)
        {
            ans.push_back(it.first);
        }
    }

    return ans;
}

UserData *DataStore::GetUserDetails(string key)
{
    return UserStorage[key];
}

void DataStore::SetUserPassword(string key, string password)
{
    if (UserStorage.find(key) == UserStorage.end())
        return;
    if (UserStorage[key]->flags.find("nopass") != UserStorage[key]->flags.end())
        UserStorage[key]->flags.erase("nopass");

    string hashPassword = CalculateHash(password);
    UserStorage[key]->passwords = hashPassword;
}

bool DataStore::AuthenticateUser(string username, string password)
{
    if (UserStorage.find(username) == UserStorage.end())
        return false;

    UserData *user = UserStorage[username];
    if (user->flags.find("nopass") != user->flags.end())
        return true;

    return CalculateHash(password) == user->passwords;
}

bool DataStore::HasNopass(string username)
{
    if (UserStorage.find(username) == UserStorage.end())
        return false;
    return UserStorage[username]->flags.find("nopass") != UserStorage[username]->flags.end();
}

bool DataStore::SetBitMap(const string &key, uint64_t offset, bool val)
{
    GetString(key);
    if (Storage.find(key) == Storage.end())
        Storage[key] = new CacheString();

    string &bytes = Storage[key]->value;
    uint64_t byte_idx = offset >> 3;
    uint8_t mask = static_cast<uint8_t>(0x80 >> (offset & 7)); // offset 0 = MSB of byte 0

    if (byte_idx >= bytes.size())
        bytes.resize(byte_idx + 1, '\0');

    uint8_t byte = static_cast<uint8_t>(bytes[byte_idx]);
    bool old = (byte & mask) != 0;
    byte = val ? (byte | mask) : (byte & ~mask);
    bytes[byte_idx] = static_cast<char>(byte);
    return old;
}

bool DataStore::GetBitMap(const string &key, uint64_t offset)
{
    GetString(key);
    if (Storage.find(key) == Storage.end())
        return false;

    string &bytes = Storage[key]->value;
    uint64_t byte_idx = offset >> 3;
    uint8_t mask = static_cast<uint8_t>(0x80 >> (offset & 7));
    if (byte_idx >= bytes.size())
        return false;

    uint8_t byte = static_cast<uint8_t>(bytes[byte_idx]);
    return (byte & mask) != 0;
}

int DataStore::GetStringLen(const string &key)
{
    GetString(key);
    if (Storage.find(key) == Storage.end())
        return 0;

    string &bytes = Storage[key]->value;
    return bytes.size();
}

long long DataStore::GetBitCount(const string &key, uint64_t start, uint64_t end)
{
    GetString(key);
    if (Storage.find(key) == Storage.end())
        return 0;

    const string &bytes = Storage[key]->value;
    if (bytes.empty() || start >= bytes.size() || start > end)
        return 0;
    if (end >= bytes.size())
        end = bytes.size() - 1;

    long long count = 0;
    for (uint64_t i = start; i <= end; i++)
        count += __builtin_popcount(static_cast<uint8_t>(bytes[i]));
    return count;
}

long long DataStore::BitOperation(const string &dest, const string &op, const vector<string> &keys)
{
    size_t max_len = 0;
    vector<string> sources;
    for (const string &key : keys)
    { 
        sources.push_back(GetString(key));
        max_len = max(max_len, sources.back().size());
    }

    // Every source empty: Redis deletes the destination and returns 0.
    if (max_len == 0)
    {
        auto it = Storage.find(dest);
        if (it != Storage.end())
        {
            delete it->second;
            Storage.erase(it);
        }

        return 0;
    }

    string result(max_len, '\0');
    for (size_t i = 0; i < max_len; i++)
    {
        // Byte i of a source shorter than i + 1 is treated as 0.
        auto byte_at = [&](size_t s) -> uint8_t {
            return i < sources[s].size() ? static_cast<uint8_t>(sources[s][i]) : 0;
        };

        uint8_t out = byte_at(0);
        if (op == "NOT")
            out = static_cast<uint8_t>(~out);
        for (size_t s = 1; s < sources.size(); s++)
        {
            if (op == "AND")
                out &= byte_at(s);
            else if (op == "OR")
                out |= byte_at(s);
            else if (op == "XOR")
                out ^= byte_at(s);
        }

        result[i] = static_cast<char>(out);
    }

    auto it = Storage.find(dest);
    if (it != Storage.end())
        delete it->second;

    CacheString *item = new CacheString();
    item->value = std::move(result);
    Storage[dest] = item;

    return static_cast<long long>(max_len);
}