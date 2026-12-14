/**
 * @file RDB.cpp
 * @brief RDB file loading and parsing. See RDB.h.
 */
#include <fstream>
#include <cstdint>
#include "server/persistence/RDB.h"
#include "generated/EmptyRDB.h" // made by CMake from src/db/empty.rdb

RDB::RDB(const std::string &path, const std::string &name) : path_(path), name_(name) {}
void RDB::SetPath(const std::string &path) { path_ = path; }
void RDB::SetName(const std::string &name) { name_ = name; }
std::string RDB::GetName() { return name_; }
std::string RDB::GetPath() { return path_; }

std::string RDB::Load() const
{
    if (path_.empty() || name_.empty())
        return "";
    std::ifstream file(path_ + "/" + name_, std::ios::binary);

    if (!file)
        return "";
    return std::string(std::istreambuf_iterator<char>(file), {});
}

std::vector<RDBEntry> RDB::Parse() const
{
    std::vector<RDBEntry> result;
    std::string data = Load();
    if (data.size() < 9)
        return result;

    size_t cursor = 9;
    auto readByte = [&]() -> uint8_t
    {
        if (cursor >= data.size())
            return 0;
        return static_cast<uint8_t>(data[cursor++]);
    };

    auto readSize = [&](bool &is_special, uint8_t &special_byte) -> uint64_t
    {
        uint8_t b = readByte();
        uint8_t top2 = b >> 6;
        if (top2 == 0)
        {
            is_special = false;
            return b & 0x3F;
        }
        else if (top2 == 1)
        {
            is_special = false;
            return (static_cast<uint64_t>(b & 0x3F) << 8) | readByte();
        }
        else if (top2 == 2)
        {
            is_special = false;
            uint64_t len = 0;
            for (int i = 0; i < 4; i++)
                len = (len << 8) | readByte();
            return len;
        }
        else
        {
            is_special = true;
            special_byte = b & 0x3F;
            return 0;
        }
    };

    auto readString = [&]() -> std::string
    {
        bool is_special = false;
        uint8_t special_byte = 0;
        uint64_t len = readSize(is_special, special_byte);
        if (is_special)
        {
            if (special_byte == 0)
            {
                return std::to_string(static_cast<int>(static_cast<int8_t>(readByte())));
            }
            else if (special_byte == 1)
            {
                uint16_t v = readByte();
                v |= static_cast<uint16_t>(readByte()) << 8;
                return std::to_string(static_cast<int16_t>(v));
            }
            else if (special_byte == 2)
            {
                uint32_t v = readByte();
                v |= static_cast<uint32_t>(readByte()) << 8;
                v |= static_cast<uint32_t>(readByte()) << 16;
                v |= static_cast<uint32_t>(readByte()) << 24;
                return std::to_string(static_cast<int32_t>(v));
            }
            return "";
        }
        if (cursor + len > data.size())
            return "";
        std::string s = data.substr(cursor, len);
        cursor += len;
        return s;
    };

    while (cursor < data.size())
    {
        uint8_t marker = readByte();
        if (marker == 0xFF)
            break;

        if (marker == 0xFA)
        {
            readString();
            readString();
        }
        else if (marker == 0xFE)
        {
            bool sp = false;
            uint8_t sb = 0;
            readSize(sp, sb);
        }
        else if (marker == 0xFB)
        {
            bool sp = false;
            uint8_t sb = 0;
            readSize(sp, sb);
            readSize(sp, sb);
        }
        else
        {
            long long expiry_ms = -1;
            if (marker == 0xFC)
            {
                uint64_t ms = 0;
                for (int i = 0; i < 8; i++)
                    ms |= static_cast<uint64_t>(readByte()) << (i * 8);
                expiry_ms = static_cast<long long>(ms);
                marker = readByte();
            }
            else if (marker == 0xFD)
            {
                uint32_t s = 0;
                for (int i = 0; i < 4; i++)
                    s |= static_cast<uint32_t>(readByte()) << (i * 8);
                expiry_ms = static_cast<long long>(s) * 1000;
                marker = readByte();
            }

            if (marker == 0x00)
            {
                RDBEntry entry;
                entry.key = readString();
                entry.value = readString();
                if (expiry_ms != -1)
                {
                    entry.has_expiry = true;
                    entry.expiry_ms = expiry_ms;
                }
                result.push_back(entry);
            }
        }
    }

    return result;
}

std::string RDB::GetEmpty()
{
    return std::string(reinterpret_cast<const char *>(kEmptyRdb), kEmptyRdbSize);
}

std::string RDB::EncodeForReplication(const std::string &rdb)
{
    return "$" + std::to_string(rdb.size()) + "\r\n" + rdb;
}
