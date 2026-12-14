/**
 * @file Reply.h
 * @brief The in-memory form of one reply received from the server.
 */
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace cli
{

/**
 * @brief One RESP reply (it may contain other replies, for arrays).
 *
 * The server answers every command with a RESP value. The Connection
 * class reads those bytes and builds a Reply, and the Formatter turns
 * the Reply into text for the user.
 */
struct Reply
{
    /// The kinds of reply that RESP2 can send.
    enum class Type
    {
        Status,  ///< Simple string, e.g. `+OK`.
        Error,   ///< Error message, e.g. `-ERR unknown command`.
        Integer, ///< Number, e.g. `:42`.
        Bulk,    ///< Binary-safe string, e.g. `$5\r\nhello`.
        Nil,     ///< "No value" (`$-1` or `*-1`).
        Array,   ///< List of other replies, e.g. `*2 ...`.
    };

    Type type = Type::Nil;                       ///< Which kind of reply this is.
    std::string str;                             ///< Text for Status, Error, Integer and Bulk.
    std::vector<std::unique_ptr<Reply>> elements; ///< Child replies (only for Array).
};

} // namespace cli
