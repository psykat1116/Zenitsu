/**
 * @file DataStore.h
 * @brief In-memory storage for every data type (strings, lists, streams, sorted sets, geo, users).
 */
#pragma once
#include <set>
#include <map>
#include <deque>
#include <mutex>
#include <string>
#include <vector>
#include <utility>

#include "server/types.h"
#include "server/persistence/RDB.h"

using namespace std;

/**
 * @brief Holds all the data and the lists of blocked/subscribed clients.
 *
 * CommandHandler decides *what* to do; DataStore does the actual reading
 * and writing. It knows nothing about RESP or sockets.
 */
class DataStore
{
private:
    RDB &rdb_;                                                    ///< RDB file to load at startup.
    mutex blocked_mutex;                                          ///< Guards the blocked-client lists.
    map<string, CacheSet *> SetStorage;                           ///< Sorted sets (also used for geo).
    map<string, CacheString *> Storage;                           ///< String keys.
    map<string, UserData *> UserStorage;                          ///< ACL users.
    map<string, CacheList *> ListStorage;                         ///< Lists keys.
    map<int, set<string>> ClientChannels;                         ///< Channels each client is subscribed to.
    map<string, set<int>> ChannelSubscribers;                     ///< Clients subscribed to each channel.
    map<string, vector<CacheStream *>> StreamStorage;             ///< Streams (entries in ID order).
    map<string, deque<BlockedClient>> BlockedClients;             ///< Clients waiting in BLPOP, per key.
    map<string, deque<BlockedStreamClient>> BlockedStreamClients; ///< Clients waiting in XREAD BLOCK, per key.

    /// @brief Loads the string keys from the RDB file, skipping ones that already expired.
    void LoadFromRDB();

    /**
     * @brief Turns a geohash score back into latitude/longitude.
     * @param score 52-bit geohash stored as a sorted-set score.
     * @return The center of the geohash cell.
     */
    Location DecodeLocation(uint64_t score);

    /**
     * @brief Splits a stream ID into its two parts.
     * @param str ID such as "1526919030474-0".
     * @return {"1526919030474", "0"} (milliseconds, sequence).
     */
    pair<string, string> GetSplit(const string &str);

    /**
     * @brief Compares two stream IDs.
     * @param first  ID such as "5-1".
     * @param second ID such as "5-2".
     * @return true if @p first is smaller than @p second.
     */
    bool CompareID(const string &first, const string &second);

    /**
     * @brief Turns latitude/longitude into a geohash score.
     * @param latitude  Latitude in degrees.
     * @param longitude Longitude in degrees.
     * @return 52-bit geohash (latitude and longitude bits interleaved).
     */
    uint64_t EncodeLocation(double latitude, double longitude);

public:
    /**
     * @brief Creates the store, loads the RDB file and creates the "default" user.
     * @param rdb RDB file to load.
     */
    explicit DataStore(RDB &rdb);

    /// @brief Frees every stored value.
    ~DataStore();

    /**
     * @brief Time until the earliest blocked client times out.
     * @return Milliseconds (0 if one already timed out), or -1 if no client has a timeout.
     */
    int GetNextTimeoutMs();

    /**
     * @brief Lists all string keys that have not expired (used by KEYS).
     * @return Key names.
     */
    vector<string> GetKeys();

    /**
     * @brief Number of members in a sorted set (ZCARD).
     * @param key Sorted set name.
     * @return Member count, or 0 if the key does not exist.
     */
    int GetSetSize(string key);

    /**
     * @brief Type of a key (TYPE).
     * @param key Key name.
     * @return "string", "list", "stream", or "none".
     */
    string GetType(string key);

    /**
     * @brief Value of a string key (GET). Deletes the key if it has expired.
     * @param key Key name.
     * @return The value, or "" if missing or expired.
     */
    string GetString(string key);

    /**
     * @brief Length of a list (LLEN).
     * @param key List name.
     * @return Number of items, or 0 if the list does not exist.
     */
    int GetListLength(string key);

    /**
     * @brief Adds 1 to a number stored as a string (INCR).
     *
     * A missing key starts at 0, so the result is "1".
     *
     * @param key Key name.
     * @return The new value, or "-1" if the current value is not an integer.
     */
    string IncreaseKey(string &key);

    /**
     * @brief Tells whether a user may log in without a password.
     * @param username User name.
     * @return true if the user exists and has the "nopass" flag.
     */
    bool HasNopass(string username);

    /**
     * @brief Gets a user's flags and password hash (ACL GETUSER).
     * @param key User name.
     * @return Pointer to the user's data (null if the user does not exist).
     */
    UserData *GetUserDetails(string key);

    /**
     * @brief Removes and returns blocked clients whose timeout has passed.
     * @return Their sockets.
     */
    vector<int> CollectTimedOutClients();

    /**
     * @brief Removes a disconnected client from every blocked list.
     * @param fd The client's socket.
     */
    void UnblockDisconnectedClient(int fd);

    /**
     * @brief 0-based position of a member in a sorted set, lowest score first (ZRANK).
     * @param key         Sorted set name.
     * @param indentifier Member name.
     * @return The rank, or -1 if the set or member does not exist.
     */
    int GetRank(string key, string indentifier);

    /**
     * @brief Removes up to @p count items from the front of a list (LPOP).
     * @param key   List name.
     * @param count How many items to remove.
     * @return The removed items, in order (empty if the list is empty or missing).
     */
    deque<string> PopList(string key, int count);

    /**
     * @brief Clients subscribed to a channel (used by PUBLISH).
     * @param channel Channel name.
     * @return Their sockets.
     */
    set<int> GetSubscribers(const string &channel);

    /**
     * @brief Items between two positions of a list, both included (LRANGE).
     *
     * Negative positions count from the end (-1 = last item).
     *
     * @param key List name.
     * @param l   Start position.
     * @param r   End position.
     * @return The items (empty if the range is empty or the list is missing).
     */
    deque<string> GetList(string key, int l, int r);

    /**
     * @brief Score of a member in a sorted set (ZSCORE).
     * @param key       Sorted set name.
     * @param value_key Member name.
     * @return The score, or NaN if the set or member does not exist.
     */
    double GetSetScore(string key, string value_key);

    /**
     * @brief Removes members from a sorted set (ZREM).
     * @param key   Sorted set name.
     * @param items Members to remove.
     * @return How many members were actually removed.
     */
    int RemoveSet(string key, vector<string> &items);

    /**
     * @brief Appends items to the end of a list, creating it if needed (RPUSH).
     * @param key   List name.
     * @param items Items to add, in order.
     * @return The new list length.
     */
    int SetListBack(string key, deque<string> &items);

    /**
     * @brief Sets a new password for a user and removes its "nopass" flag (ACL SETUSER >pass).
     *
     * The password is stored as a SHA-256 hash.
     *
     * @param key      User name (ignored if the user does not exist).
     * @param password Plain-text password.
     */
    void SetUserPassword(string key, string password);

    /**
     * @brief Adds items to the front of a list, one by one, creating it if needed (LPUSH).
     *
     * Like Redis, `LPUSH k a b c` gives the list c, b, a.
     *
     * @param key   List name.
     * @param items Items to add.
     * @return The new list length.
     */
    int SetListFront(string key, deque<string> &items);

    /**
     * @brief Subscribes a client to a channel (SUBSCRIBE).
     * @param channel   Channel name.
     * @param client_fd The client's socket.
     * @return How many channels this client is now subscribed to.
     */
    int Subscribe(const string &channel, int client_fd);

    /**
     * @brief Members of a sorted set between two ranks, both included (ZRANGE).
     *
     * Negative ranks count from the end (-1 = highest score).
     *
     * @param key Sorted set name.
     * @param l   Start rank.
     * @param r   End rank.
     * @return Member names, lowest score first.
     */
    vector<string> GetSetRange(string key, int l, int r);

    /**
     * @brief Unsubscribes a client from a channel (UNSUBSCRIBE).
     * @param channel   Channel name.
     * @param client_fd The client's socket.
     * @return How many channels this client is still subscribed to.
     */
    int Unsubscribe(const string &channel, int client_fd);

    /**
     * @brief Stores a string value, replacing any old value (SET).
     * @param key    Key name.
     * @param value  Value to store.
     * @param ttl_ms Time to live in milliseconds, or -1 for no expiry.
     */
    void SetString(string &key, string &value, int ttl_ms);

    /**
     * @brief Checks a user's password (AUTH).
     * @param username User name.
     * @param password Plain-text password.
     * @return true if the user exists and either has "nopass" or the password matches.
     */
    bool AuthenticateUser(string username, string password);

    /**
     * @brief Gives one item from a list to the longest-waiting BLPOP client.
     *
     * Clients whose timeout already passed are skipped.
     *
     * @param key List that just received items.
     * @return {client socket, popped item}, or {-1, ""} if nobody was served.
     */
    pair<int, string> NotifyBlockedClient(const string &key);

    /**
     * @brief Distance between two members of a geo set, in meters (GEODIST).
     * @param key   Geo set name.
     * @param city1 First member.
     * @param city2 Second member.
     * @return Distance in meters, or -1 if the set or a member does not exist.
     */
    double GetDistance(string key, string city1, string city2);

    /**
     * @brief Adds or updates members of a sorted set (ZADD).
     * @param key   Sorted set name (created if missing).
     * @param items {score, member} pairs.
     * @return How many *new* members were added (updates are not counted).
     */
    int SetSet(string key, vector<pair<double, string>> &items);

    /**
     * @brief Puts a client on the BLPOP waiting list for a key.
     * @param key       List to wait on.
     * @param fd        The client's socket.
     * @param timeout_s Timeout in seconds; 0 means wait forever.
     */
    void BlockClient(const string &key, int fd, double timeout_s);

    /**
     * @brief Positions of members of a geo set (GEOPOS).
     * @param key    Geo set name.
     * @param cities Member names.
     * @return One location per member; {-1, -1} for a member that does not exist.
     *         Empty if the set does not exist.
     */
    vector<Location> GetLocation(string key, vector<string> &cities);

    /**
     * @brief Entries newer than the given IDs, for several streams (XREAD).
     * @param key_value All keys first, then all IDs: {k1, k2, id1, id2}.
     * @return For each key, the entries with an ID greater than its ID.
     */
    vector<vector<CacheStream *>> GetStream(vector<string> &key_value);

    /**
     * @brief Entries of a stream between two IDs, both included (XRANGE).
     * @param key   Stream name.
     * @param left  Start ID, or "-" for the first entry. May omit the sequence part.
     * @param right End ID, or "+" for the last entry. May omit the sequence part.
     * @return The matching entries, oldest first.
     */
    vector<CacheStream *> GetStreamRange(string key, string left, string right);

    /**
     * @brief Adds an entry to a stream (XADD).
     * @param key  Stream name (created if missing).
     * @param id   "*" (auto ID), "<ms>-*" (auto sequence) or an explicit "<ms>-<seq>".
     * @param data Field/value pairs of the entry.
     * @return The new entry's ID, "-1" if the ID is 0-0, or "-2" if the ID
     *         is not greater than the last entry's ID.
     */
    string SetStream(string key, string id, vector<pair<string, string>> &data);

    /**
     * @brief Adds or updates a member of a geo set (GEOADD).
     * @param key       Geo set name.
     * @param latitude  Latitude in degrees.
     * @param longitude Longitude in degrees.
     * @param member    Member name.
     * @return 1 if the member is new, 0 if it was updated.
     */
    int SetLocation(string key, double latitude, double longitude, string member);

    /**
     * @brief Finds XREAD BLOCK clients that can now be answered, and removes them from the list.
     * @param key Stream that just received an entry.
     * @return For each client that can be answered: {socket, entries newer than its last ID}.
     */
    vector<pair<int, vector<CacheStream *>>> DrainBlockedStreamClients(const string &key);

    /**
     * @brief Puts a client on the XREAD BLOCK waiting list for a stream.
     * @param key        Stream to wait on.
     * @param fd         The client's socket.
     * @param timeout_ms Timeout in milliseconds; 0 means wait forever.
     * @param last_id    Only entries newer than this ID count. "$" means "newer than the current last entry".
     */
    void BlockStreamClient(const string &key, int fd, long long timeout_ms, const string &last_id);

    /**
     * @brief Members of a geo set within a radius of a point (GEOSEARCH ... BYRADIUS).
     * @param key    Geo set name.
     * @param lat    Center latitude (text).
     * @param lon    Center longitude (text).
     * @param radius Radius (text).
     * @param unit   "m", "km" or "mi".
     * @return Names of members inside the circle.
     */
    vector<string> GetLocationSearch(string key, string lat, string lon, string radius, string unit);

    /**
     * @brief Sets or clears one bit of the string at key (SETBIT), growing it with zero bytes as needed.
     *
     * A missing (or expired) key is created as an empty string first.
     * @param key    String key to change.
     * @param offset Bit offset; 0 is the most significant bit of the first byte.
     * @param val    true sets the bit to 1, false clears it to 0.
     * @return The bit's previous value (false if the string was too short to hold it).
     */
    bool SetBitMap(const string &key, uint64_t offset, bool val);

    /**
     * @brief Reads one bit of the string at key (GETBIT).
     * @param key    String key to read.
     * @param offset Bit offset; 0 is the most significant bit of the first byte.
     * @return The bit's value; false if the key is missing, expired, or shorter than the offset.
     */
    bool GetBitMap(const string &key, uint64_t offset);

    /**
     * @brief Length in bytes of the string at key (STRLEN).
     * @param key String key to measure.
     * @return Number of bytes in the value; 0 if the key is missing or expired.
     */
    int GetStringLen(const string &key);

    /**
     * @brief Counts the 1 bits in a byte range of the string at key (BITCOUNT).
     *
     * The range is in bytes, not bits, and both ends are inclusive.
     * An end past the string is treated as its last byte.
     * @param key   String key to read.
     * @param start First byte to count.
     * @param end   Last byte to count; pass UINT64_MAX to count to the end.
     * @return Number of set bits; 0 if the key is missing or expired, start is past the end, or start > end.
     */
    long long GetBitCount(const string &key, uint64_t start, uint64_t end);

    /**
     * @brief Runs a bitwise operation over source strings and stores the result at dest (BITOP).
     *
     * Shorter sources, and missing or expired keys, are treated as padded with zero bytes,
     * so the result is as long as the longest source. dest is replaced by a new string,
     * without an expiry. If every source is empty, dest is deleted instead.
     * @param dest Key to store the result at.
     * @param op   "AND", "OR", "XOR" or "NOT" (upper case). NOT takes exactly one key.
     * @param keys Source keys; must be strings or missing (the caller checks types).
     * @return Length of the result in bytes; 0 if dest was deleted.
     */
    long long BitOperation(const string &dest, const string &op, const vector<string> &keys);
};
