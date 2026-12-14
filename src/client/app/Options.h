/**
 * @file Options.h
 * @brief Command-line options of zenitsu-cli and the code that reads them.
 */
#pragma once

#include <string>
#include <vector>

namespace cli
{

/**
 * @brief Everything the user can set on the zenitsu-cli command line.
 */
struct Options
{
    std::string host = "127.0.0.1";   ///< Server address (`-h`).
    int port = 6379;                  ///< Server port (`-p`).
    std::string password;             ///< Sent with AUTH after connecting (`-a`). Empty = no AUTH.
    int db = -1;                      ///< Database for SELECT after connecting (`-n`). -1 = no SELECT.
    bool raw = false;                 ///< Print replies without quotes/labels (`--raw`).
    bool show_help = false;           ///< `--help` was given.
    std::vector<std::string> command; ///< Command to run once. Empty = start the interactive prompt.
};

/**
 * @brief Reads the program arguments into an Options struct.
 *
 * The first argument that is not an option starts the command, and
 * everything after it belongs to the command. For example:
 * `zenitsu-cli -p 6380 SET key -1` -> port 6380, command {"SET", "key", "-1"}.
 *
 * @param argc    Argument count from main().
 * @param argv    Argument values from main().
 * @param options Filled with the parsed values.
 * @return false (after printing an error) if an option is unknown or has a bad value.
 */
bool ParseOptions(int argc, char **argv, Options &options);

/// @brief Prints the list of options to stdout.
void PrintUsage();

} // namespace cli
