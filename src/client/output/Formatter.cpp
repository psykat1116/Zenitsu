/**
 * @file Formatter.cpp
 * @brief Reply-to-text formatting for zenitsu-cli. See Formatter.h.
 */
#include "client/output/Formatter.h"

#include <cctype>
#include <cstdio>

namespace cli
{

std::string Quote(const std::string &s)
{
    std::string out = "\"";
    for (unsigned char c : s)
    {
        switch (c)
        {
        case '\\': out += "\\\\"; break;
        case '"':  out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        case '\a': out += "\\a"; break;
        case '\b': out += "\\b"; break;
        default:
            if (std::isprint(c))
            {
                out += static_cast<char>(c);
            }
            else
            {
                char hex[5];
                std::snprintf(hex, sizeof(hex), "\\x%02x", c);
                out += hex;
            }
        }
    }
    return out + "\"";
}

std::string FormatPretty(const Reply &reply, size_t indent)
{
    switch (reply.type)
    {
    case Reply::Type::Status:  return reply.str;
    case Reply::Type::Error:   return "(error) " + reply.str;
    case Reply::Type::Integer: return "(integer) " + reply.str;
    case Reply::Type::Bulk:    return Quote(reply.str);
    case Reply::Type::Nil:     return "(nil)";
    case Reply::Type::Array:
    {
        if (reply.elements.empty())
            return "(empty array)";

        // Right-align the numbers so " 9)" and "10)" line up.
        const size_t width = std::to_string(reply.elements.size()).size();

        std::string out;
        for (size_t i = 0; i < reply.elements.size(); i++)
        {
            std::string number = std::to_string(i + 1);
            std::string prefix = std::string(width - number.size(), ' ') + number + ") ";

            if (i > 0)
                out += "\n" + std::string(indent, ' ');
            out += prefix + FormatPretty(*reply.elements[i], indent + prefix.size());
        }
        return out;
    }
    }
    return {};
}

std::string FormatRaw(const Reply &reply)
{
    switch (reply.type)
    {
    case Reply::Type::Nil:
        return "";

    case Reply::Type::Array:
    {
        std::string out;
        for (size_t i = 0; i < reply.elements.size(); i++)
        {
            if (i > 0)
                out += "\n";
            out += FormatRaw(*reply.elements[i]);
        }
        return out;
    }

    default:
        return reply.str;
    }
}

std::string Format(const Reply &reply, bool raw)
{
    return raw ? FormatRaw(reply) : FormatPretty(reply);
}

} // namespace cli
