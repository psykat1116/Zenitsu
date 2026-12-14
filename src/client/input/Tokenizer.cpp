/**
 * @file Tokenizer.cpp
 * @brief Command-line splitting for zenitsu-cli. See Tokenizer.h.
 */
#include "client/input/Tokenizer.h"

#include <algorithm>
#include <cctype>

namespace cli
{

namespace
{

/**
 * @brief Tells whether a character is a hexadecimal digit (0-9, a-f, A-F).
 * @param c Character to check.
 * @return true if it is a hex digit.
 */
bool IsHex(char c) { return std::isxdigit(static_cast<unsigned char>(c)) != 0; }

/**
 * @brief Reads a "double quoted" argument.
 * @param line Full input line.
 * @param i    Position just after the opening quote; moved past the closing quote.
 * @param tok  The decoded text is appended here.
 * @return false if the closing quote is missing.
 */
bool ReadDoubleQuoted(const std::string &line, size_t &i, std::string &tok)
{
    const size_t n = line.size();
    while (i < n)
    {
        char c = line[i++];
        if (c == '"')
            return true;

        if (c != '\\' || i >= n)
        {
            tok += c;
            continue;
        }

        char esc = line[i++];
        switch (esc)
        {
        case 'n': tok += '\n'; break;
        case 't': tok += '\t'; break;
        case 'r': tok += '\r'; break;
        case 'a': tok += '\a'; break;
        case 'b': tok += '\b'; break;
        case 'x':
            if (i + 1 < n && IsHex(line[i]) && IsHex(line[i + 1]))
            {
                tok += static_cast<char>(std::stoi(line.substr(i, 2), nullptr, 16));
                i += 2;
            }
            else
            {
                tok += 'x';
            }
            break;
        default: tok += esc; // covers \\ and \"
        }
    }
    return false;
}

/**
 * @brief Reads a 'single quoted' argument (no escapes except \').
 * @param line Full input line.
 * @param i    Position just after the opening quote; moved past the closing quote.
 * @param tok  The text is appended here.
 * @return false if the closing quote is missing.
 */
bool ReadSingleQuoted(const std::string &line, size_t &i, std::string &tok)
{
    const size_t n = line.size();
    while (i < n)
    {
        char c = line[i++];
        if (c == '\'')
            return true;

        if (c == '\\' && i < n && line[i] == '\'')
        {
            tok += '\'';
            i++;
        }
        else
        {
            tok += c;
        }
    }
    return false;
}

} // namespace

bool Tokenize(const std::string &line, std::vector<std::string> &out)
{
    out.clear();
    std::string tok;
    bool in_token = false; // lets "" produce an empty argument
    size_t i = 0;

    while (i < line.size())
    {
        char c = line[i];

        if (std::isspace(static_cast<unsigned char>(c)))
        {
            if (in_token)
            {
                out.push_back(tok);
                tok.clear();
                in_token = false;
            }
            i++;
        }
        else if (c == '"')
        {
            in_token = true;
            i++;
            if (!ReadDoubleQuoted(line, i, tok))
                return false;
        }
        else if (c == '\'')
        {
            in_token = true;
            i++;
            if (!ReadSingleQuoted(line, i, tok))
                return false;
        }
        else
        {
            in_token = true;
            tok += c;
            i++;
        }
    }

    if (in_token)
        out.push_back(tok);
    return true;
}

std::string ToUpper(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return s;
}

} // namespace cli
