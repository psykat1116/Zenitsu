/**
 * @file CommandHandler.h
 * @brief Runs commands: reads a RESP command and returns the RESP reply.
 */
#pragma once
#include <map>
#include <set>
#include <deque>
#include <queue>
#include <vector>
#include <string>
#include <chrono>

#include "server/persistence/RDB.h"
#include "server/store/DataStore.h"

using namespace std;

/**
 * @brief The "brain" of the server: one place where every command is handled.
 *
 * The server calls SetClient() to say who is talking, then Process() with
 * the raw command. CommandHandler checks auth, handles transactions,
 * pub/sub, replication and AOF, and uses DataStore to read/write data.
 */
class CommandHandler
{
private:
    RDB &rdb_;                                     ///< RDB file info (CONFIG GET dir/dbfilename, PSYNC).
    AppendFile af_;                                ///< AOF settings.
    int client_fd_;                                ///< Client whose command is being processed.
    bool is_master_;                               ///< true = master, false = replica.
    DataStore &store;                              ///< Where the data lives.
    string server_id_;                             ///< Replication ID of this server.
    set<int> replica_fds;                          ///< Sockets of connected replicas.
    map<int, bool> pub_sub_map;                    ///< Clients in subscribe mode.
    map<int, string> client_auth_;                 ///< Logged-in user of each client.
    uint64_t offset = 0, master_offset = 0;        ///< Replication offsets (bytes processed / bytes sent to replicas).
    map<int, uint64_t> replica_ack_offsets;        ///< Last offset each replica acknowledged.
    map<int, map<string, bool>> client_watch_queue; ///< Keys each client WATCHes (true = unchanged, false = modified since WATCH).
    map<int, pair<bool, queue<string>>> wait_queue; ///< Per client: inside MULTI? + queued commands.

    int wait_fd_ = -1;                             ///< Client waiting on WAIT, or -1.
    int wait_required_ = 0;                        ///< How many replicas WAIT needs.
    uint64_t wait_target_ = 0;                     ///< Offset replicas must reach for WAIT.
    bool wait_active_ = false;                     ///< Is a WAIT in progress?
    bool skip_offset_ = false;                     ///< Do not count the next command in the offset.
    chrono::steady_clock::time_point wait_deadline_; ///< When the current WAIT gives up.

    /**
     * @brief Answers the pending WAIT if enough replicas caught up or time ran out.
     *
     * Sends `:<count>` to the waiting client and clears the WAIT.
     */
    void TryResolvePendingWait();

    /**
     * @brief Gets the command name from a raw RESP command.
     * @param input Raw command, e.g. `*1\r\n$4\r\nPING\r\n`.
     * @return The name in upper case (e.g. "ping" gives "PING"), or "UNKNOWN" if it cannot be read.
     */
    string GetOperation(const string &input);

    /**
     * @brief After a list push, gives items to clients blocked in BLPOP on that key.
     * @param key The list that just received items.
     */
    void TryWakeBlockedClient(const string &key);

    /**
     * @brief Sends a write command to every connected replica.
     * @param input Raw RESP command. Its size is added to the master offset.
     */
    void PropagateToReplicas(const string &input);

    /**
     * @brief After an XADD, answers clients blocked in XREAD on that stream.
     * @param key The stream that just received an entry.
     */
    void TryWakeBlockedStreamClient(const string &key);

    /**
     * @brief Builds the RESP reply for XREAD for a single stream.
     * @param key     Stream name.
     * @param entries Entries to include.
     * @return The RESP-encoded reply.
     */
    string BuildXReadResponse(const string &key, const vector<CacheStream *> &entries);

public:
    /**
     * @brief Creates the handler.
     * @param s         The data store.
     * @param rdb       RDB file info.
     * @param server_id Replication ID of this server.
     * @param is_master true if this server is a master, false if it is a replica.
     */
    CommandHandler(DataStore &s, RDB &rdb, string &server_id, bool is_master = true);

    /**
     * @brief Says which client the next Process() call is for.
     *
     * Also logs the client in as "default" if that user has no password.
     *
     * @param fd The client's socket.
     */
    void SetClient(int fd);

    /**
     * @brief How long the event loop may sleep before something times out.
     *
     * Looks at blocked BLPOP/XREAD clients and at a pending WAIT.
     *
     * @return Milliseconds until the next timeout, or -1 if nothing is waiting.
     */
    int GetNextTimeOutMs();

    /// @brief Answers a pending WAIT if it is now complete. Called once per loop turn.
    void FlushPendingWait();

    /**
     * @brief Runs one command and returns the reply.
     * @param input One complete RESP command from the current client.
     * @return The RESP reply to send back. Empty if nothing should be sent
     *         (for example when the reply was already sent, or the client is now blocked).
     */
    string Process(string &input);

    /**
     * @brief Re-runs every command stored in the AOF files.
     *
     * Called once at startup (only when `--appendonly yes`) to rebuild the data.
     */
    void ReplayAOF();

    /**
     * @brief Appends a write command to the current AOF file.
     * @param input Raw RESP command.
     */
    void AppendToAOF(string input);

    /**
     * @brief Cleans up everything stored for a client that has disconnected.
     *
     * Removes it from blocked lists, transactions, watches, replicas and auth.
     *
     * @param fd The client's socket.
     */
    void OnClientDisconnect(int fd);

    /**
     * @brief Finds blocked clients whose timeout has passed.
     * @return Their sockets. The caller sends each one a nil reply.
     */
    vector<int> CollectTimedOutClients();

    /**
     * @brief Stores the AOF settings from the command line.
     * @param af The AOF settings.
     */
    void SetAOFConfig(const AppendFile &af);
};
