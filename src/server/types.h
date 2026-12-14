/**
 * @file types.h
 * @brief Plain data structs shared by the server modules.
 */
#pragma once
#include <set>
#include <map>
#include <deque>
#include <chrono>
#include <string>

using namespace std;

/// Clock used for blocking-command timeouts.
using Clock = chrono::steady_clock;
/// A moment on Clock.
using TimePoint = chrono::time_point<Clock>;

/// A string value with an optional expiry time.
struct CacheString
{
    string value;
    bool has_expiry = false;
    chrono::time_point<chrono::system_clock> expiry_time;
};

/// A point on Earth, in degrees.
struct Location
{
    double latitude;
    double longitude;
};

/// A list value. `count` always equals `items.size()`.
struct CacheList
{
    int count = 0;
    deque<string> items;
};

/// One stream entry: its ID ("<ms>-<seq>") and its field/value pairs.
struct CacheStream
{
    string id;
    map<string, string> dataMap;
};

/// A sorted set: member -> score lookup, plus members ordered by (score, name).
struct CacheSet
{
    map<string, double> data_map;
    set<pair<double, string>> items;
};

/// A client waiting in BLPOP.
struct BlockedClient
{
    int fd;
    bool has_timeout;
    TimePoint expiry;
};

/// A client waiting in XREAD BLOCK; only entries newer than `last_id` wake it.
struct BlockedStreamClient
{
    int fd;
    bool has_timeout;
    TimePoint expiry;
    string last_id;
};

/// One string key read from an RDB file. `expiry_ms` is a Unix time in milliseconds.
struct RDBEntry
{
    string key;
    string value;
    bool has_expiry = false;
    long long expiry_ms = 0;
};

/// An ACL user: flags (e.g. "nopass") and SHA-256 password hash.
struct UserData
{
    set<string> flags;
    string passwords = "";
};

/// AOF (append-only file) settings from the command line.
struct AppendFile
{
    string dir;
    string manifestfile = "";
    string appendonly = "no";
    string appendfsync = "everysec";
    string appenddirname = "appendonlydir";
    string appendfilename = "appendonly.aof";
};