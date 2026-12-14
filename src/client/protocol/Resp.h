/**
 * @file Resp.h
 * @brief RESP encoding and decoding for zenitsu-cli (no sockets here).
 *
 * RESP is the format Redis uses on the wire.
 *
 * Encoding (client -> server): a command is sent as an array of bulk strings.
 * @code
 *   {"SET", "name", "Alice"}
 *   -> "*3\r\n$3\r\nSET\r\n$4\r\nname\r\n$5\r\nAlice\r\n"
 * @endcode
 *
 * Decoding (server -> client): the first byte tells the type.
 * | Byte | Type    | Example                 |
 * |------|---------|-------------------------|
 * | `+`  | Status  | `+OK\r\n`               |
 * | `-`  | Error   | `-ERR wrong type\r\n`   |
 * | `:`  | Integer | `:42\r\n`               |
 * | `$`  | Bulk    | `$5\r\nhello\r\n`       |
 * | `*`  | Array   | `*2\r\n:1\r\n:2\r\n`    |
 */
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "client/protocol/Reply.h"

namespace cli
{

/**
 * @brief Turns a plain command into RESP bytes.
 * @param args Command name and arguments, e.g. {"GET", "name"}.
 * @return The RESP-encoded request, ready to send.
 */
std::string EncodeCommand(const std::vector<std::string> &args);

/**
 * @brief Turns RESP bytes from the server back into Reply objects.
 *
 * Bytes can arrive in pieces, so the decoder keeps a buffer:
 * call Feed() with whatever arrived, then Next() to get a reply.
 * Next() returns nullptr until a whole reply is available.
 *
 * @code
 * RespDecoder decoder;
 * decoder.Feed("$5\r\nhel");   // only part of the reply
 * decoder.Next();              // -> nullptr (need more bytes)
 * decoder.Feed("lo\r\n");
 * decoder.Next();              // -> Bulk "hello"
 * @endcode
 */
class RespDecoder
{
public:
    /**
     * @brief Adds received bytes to the internal buffer.
     * @param bytes Bytes that arrived from the server.
     */
    void Feed(std::string_view bytes);

    /**
     * @brief Takes the next complete reply out of the buffer.
     * @return The reply, or nullptr if the buffer does not hold a complete reply yet.
     * @throws std::runtime_error if the bytes are not valid RESP.
     */
    std::unique_ptr<Reply> Next();

    /// @brief Throws away any buffered bytes (used after reconnecting).
    void Reset();

private:
    /**
     * @brief Tries to parse one reply that starts at @p pos.
     * @param pos Read position in the buffer. Moved past the reply on success.
     * @return The reply, or nullptr if the buffer ends before the reply does.
     * @throws std::runtime_error if the bytes are not valid RESP.
     */
    std::unique_ptr<Reply> Parse(size_t &pos) const;

    std::string buffer_; ///< Bytes received but not yet turned into replies.
};

} // namespace cli
