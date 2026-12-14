/**
 * @file main.cpp
 * @brief Entry point of zenitsu-cli, the command-line client for this server.
 *
 * How a command travels:
 *
 *   you type:  SET name "Alice"                       (plain text)
 *   Tokenizer: {"SET", "name", "Alice"}               (list of words)
 *   ClientHandler -> EncodeCommand (Resp.h)           (RESP bytes)
 *   Connection: sends bytes / receives bytes           (network only)
 *   ClientHandler -> RespDecoder (Resp.h)             (Reply object)
 *   Formatter:  OK                                     (plain text again)
 *
 * Session drives these steps; Options reads the command-line flags.
 */

#include <csignal>

#include "client/app/Options.h"
#include "client/app/Session.h"

/**
 * @brief Program entry point.
 * @param argc Number of command-line arguments.
 * @param argv Command-line arguments.
 * @return 0 on success, 1 on error.
 */
int main(int argc, char **argv)
{
    // If the server disconnects, send() should return an error instead of killing us.
    std::signal(SIGPIPE, SIG_IGN);

    cli::Options options;
    if (!cli::ParseOptions(argc, argv, options))
        return 1;

    if (options.show_help)
    {
        cli::PrintUsage();
        return 0;
    }

    cli::Session session(options);
    return session.Run();
}
