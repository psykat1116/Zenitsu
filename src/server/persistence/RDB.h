/**
 * @file RDB.h
 * @brief Reading RDB snapshot files (Redis's binary save format).
 */
#pragma once
#include <string>
#include <vector>
#include "server/types.h"

/**
 * @brief Knows where the RDB file is and how to read keys out of it.
 *
 * The file is `<path>/<name>`, e.g. `/var/lib/zenitsu/dump.rdb`.
 */
class RDB
{
public:
    /**
     * @brief Remembers the location of the RDB file. Does not read it yet.
     * @param path Folder that holds the file (`--dir`).
     * @param name File name (`--dbfilename`).
     */
    explicit RDB(const std::string &path = "/tmp/zenitsu-data", const std::string &name = "dump.rdb");

    /// @brief Gets the folder of the RDB file.
    /// @return The folder path.
    std::string GetPath();

    /// @brief Gets the file name of the RDB file.
    /// @return The file name.
    std::string GetName();

    /**
     * @brief Reads the whole RDB file into memory.
     * @return The raw bytes, or an empty string if the file is missing.
     */
    std::string Load() const;

    /**
     * @brief Returns an empty RDB snapshot.
     *
     * The bytes come from `src/db/empty.rdb`, which CMake builds into
     * the program. A master sends this to a new replica during PSYNC.
     *
     * @return The raw bytes of an empty RDB file.
     */
    static std::string GetEmpty();

    /**
     * @brief Reads the RDB file and returns every string key in it.
     *
     * Metadata, database selectors and resize hints are skipped. Expiry
     * times (in seconds or milliseconds) are kept on each entry.
     *
     * @return All key/value pairs found (empty if the file is missing).
     */
    std::vector<RDBEntry> Parse() const;

    /// @brief Changes the folder of the RDB file.
    /// @param path New folder.
    void SetPath(const std::string &path);

    /// @brief Changes the file name of the RDB file.
    /// @param name New file name.
    void SetName(const std::string &name);

    /**
     * @brief Wraps RDB bytes the way they are sent to a replica.
     *
     * Format: `$<length>\r\n<bytes>` (like a bulk string, but with no
     * trailing `\r\n`).
     *
     * @param rdb Raw RDB bytes.
     * @return The bytes ready to send.
     */
    static std::string EncodeForReplication(const std::string &rdb);

private:
    std::string path_; ///< Folder of the RDB file.
    std::string name_; ///< File name of the RDB file.
};
