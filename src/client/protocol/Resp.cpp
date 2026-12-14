/**
 * @file Resp.cpp
 * @brief RESP encoding/decoding for zenitsu-cli. See Resp.h.
 */
#include "client/protocol/Resp.h"

#include <stdexcept>

namespace cli
{

namespace
{

/**
 * @brief Turns the length field of a `$` or `*` line into a number.
 * @param text The digits after the type byte, e.g. "5" or "-1".
 * @return The length (negative means nil).
 * @throws std::runtime_error if @p text is not a number.
 */
long ParseLength(const std::string &text)
{
    try
    {
        size_t used = 0;
        long value = std::stol(text, &used);
        if (used == text.size())
            return value;
    }
    catch (...)
    {
    }
    throw std::runtime_error("Protocol error: bad length '" + text + "'");
}

} // namespace

std::string EncodeCommand(const std::vector<std::string> &args)
{
    // *<number of args>\r\n, then $<length>\r\n<data>\r\n for each arg.
    std::string out = "*" + std::to_string(args.size()) + "\r\n";
    for (const auto &arg : args)
        out += "$" + std::to_string(arg.size()) + "\r\n" + arg + "\r\n";
    return out;
}

void RespDecoder::Feed(std::string_view bytes) { buffer_.append(bytes); }

void RespDecoder::Reset() { buffer_.clear(); }

std::unique_ptr<Reply> RespDecoder::Next()
{
    size_t pos = 0;
    auto reply = Parse(pos);
    if (reply)
        buffer_.erase(0, pos); // drop the bytes we just used
    return reply;
}

std::unique_ptr<Reply> RespDecoder::Parse(size_t &pos) const
{
    // Every reply starts with one line: <type byte><text>\r\n
    size_t end = buffer_.find("\r\n", pos);
    if (end == std::string::npos)
        return nullptr;
    if (end == pos)
        throw std::runtime_error("Protocol error: empty reply line");

    const char type = buffer_[pos];
    const std::string text = buffer_.substr(pos + 1, end - pos - 1);
    size_t next = end + 2;

    auto reply = std::make_unique<Reply>();
    switch (type)
    {
    case '+':
        reply->type = Reply::Type::Status;
        reply->str = text;
        break;

    case '-':
        reply->type = Reply::Type::Error;
        reply->str = text;
        break;

    case ':':
        reply->type = Reply::Type::Integer;
        reply->str = text;
        break;

    case '$':
    {
        long length = ParseLength(text);
        if (length < 0)
            break; // nil
        if (buffer_.size() < next + length + 2)
            return nullptr; // data not fully here yet

        reply->type = Reply::Type::Bulk;
        reply->str = buffer_.substr(next, length);
        next += length + 2;
        break;
    }

    case '*':
    {
        long count = ParseLength(text);
        if (count < 0)
            break; // nil

        reply->type = Reply::Type::Array;
        for (long i = 0; i < count; i++)
        {
            auto element = Parse(next);
            if (!element)
                return nullptr; // an element is not fully here yet
            reply->elements.push_back(std::move(element));
        }
        break;
    }

    default:
        throw std::runtime_error("Protocol error: unexpected byte '" + std::string(1, type) + "'");
    }

    pos = next;
    return reply;
}

} // namespace cli
