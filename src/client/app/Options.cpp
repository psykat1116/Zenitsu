/**
 * @file Options.cpp
 * @brief Command-line flag parsing for zenitsu-cli. See Options.h.
 */
#include "client/app/Options.h"

#include <cstring>
#include <iostream>

namespace cli
{

namespace
{

/**
 * @brief Converts a whole string to an int.
 * @param text Text to convert, e.g. "6379".
 * @param out  Receives the number on success.
 * @return false if @p text is not a complete, valid integer.
 */
bool ToInt(const char *text, int &out)
{
    try
    {
        size_t used = 0;
        out = std::stoi(text, &used);
        return used == std::strlen(text);
    }
    catch (...)
    {
        return false;
    }
}

} // namespace

void PrintUsage()
{
    std::cout << "Usage: zenitsu-cli [OPTIONS] [command [arg ...]]\n"
                 "\n"
                 "Options:\n"
                 "  -h <host>       Server address (default: 127.0.0.1)\n"
                 "  -p <port>       Server port (default: 6379)\n"
                 "  -a <password>   Log in with AUTH after connecting\n"
                 "  -n <db>         Switch database with SELECT after connecting\n"
                 "  --raw           Print plain values (no quotes, no type labels)\n"
                 "  --help          Show this help\n"
                 "\n"
                 "Without a command, an interactive prompt starts.\n"
                 "Type 'quit' or 'exit' (or press Ctrl-D) to leave.\n";
}

bool ParseOptions(int argc, char **argv, Options &options)
{
    for (int i = 1; i < argc; i++)
    {
        const std::string arg = argv[i];

        // Once the command has started, everything else is part of it.
        if (!options.command.empty())
        {
            options.command.push_back(arg);
            continue;
        }

        if (arg == "--help")
        {
            options.show_help = true;
        }
        else if (arg == "--raw")
        {
            options.raw = true;
        }
        else if (arg == "--no-raw")
        {
            options.raw = false;
        }
        else if (arg == "-h" || arg == "-p" || arg == "-a" || arg == "-n")
        {
            if (i + 1 >= argc)
            {
                std::cerr << "Option " << arg << " needs a value\n";
                return false;
            }
            const char *value = argv[++i];

            if (arg == "-h")
                options.host = value;
            else if (arg == "-a")
                options.password = value;
            else if (!ToInt(value, arg == "-p" ? options.port : options.db))
            {
                std::cerr << "Invalid number for " << arg << ": " << value << "\n";
                return false;
            }
        }
        else if (arg == "--")
        {
            // Everything after "--" is the command, even if it starts with '-'.
            for (++i; i < argc; i++)
                options.command.push_back(argv[i]);
        }
        else if (arg.size() > 1 && arg[0] == '-')
        {
            std::cerr << "Unknown option: " << arg << " (see --help)\n";
            return false;
        }
        else
        {
            options.command.push_back(arg);
        }
    }
    return true;
}

} // namespace cli
