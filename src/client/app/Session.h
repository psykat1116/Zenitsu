/**
 * @file Session.h
 * @brief Runs commands for the user: one-shot mode and the interactive prompt.
 */
#pragma once

#include <string>
#include <vector>

#include "client/handler/ClientHandler.h"
#include "client/app/Options.h"

namespace cli
{

/**
 * @brief Takes plain text from the user and prints plain text back.
 *
 * The user only types plain commands like `SET name Alice`. Session splits
 * the line into words (Tokenizer), hands them to ClientHandler (which does
 * the RESP encoding/decoding and the networking), and prints the reply
 * (Formatter).
 *
 * - One-shot mode: `zenitsu-cli GET key` runs a single command and exits.
 * - Prompt mode:   `zenitsu-cli` reads commands line by line until quit/EOF.
 */
class Session
{
public:
    /**
     * @brief Creates a session. Does not connect yet.
     * @param options Parsed command-line options (copied).
     */
    explicit Session(Options options);

    /**
     * @brief Connects, then runs one-shot or prompt mode depending on the options.
     * @return Process exit code: 0 on success, 1 on error.
     */
    int Run();

private:
    /**
     * @brief Connects to the server and sends AUTH / SELECT if requested.
     * @return true if ready to send commands.
     */
    bool ConnectAndSetup();

    /**
     * @brief Sends AUTH and SELECT (only those the user asked for).
     * @return false (after printing the server's error) if either one fails.
     */
    bool Setup();

    /**
     * @brief Sends one command and prints its reply.
     *
     * For SUBSCRIBE / PSUBSCRIBE / SSUBSCRIBE it keeps printing incoming
     * messages until every channel is unsubscribed or the connection ends.
     *
     * @param args Command name and arguments.
     * @throws ConnectionClosed   if the server goes away.
     * @throws std::runtime_error on a protocol error.
     */
    void Execute(const std::vector<std::string> &args);

    /**
     * @brief Prints replies forever while the client is subscribed to channels.
     * @throws ConnectionClosed when the server goes away.
     */
    void ListenForMessages();

    /**
     * @brief Runs the command given on the command line, prints the reply, and returns.
     * @return 0 on success, 1 on error.
     */
    int RunOnce();

    /**
     * @brief Reads commands from stdin until "quit", "exit" or end of input.
     *
     * When stdin is a terminal a prompt like `127.0.0.1:6379>` is shown, and
     * errors do not stop the loop. When input is piped in, no prompt is shown
     * and a lost connection ends the program with exit code 1.
     *
     * @return 0 on normal exit, 1 if piped input hit a fatal error.
     */
    int RunPrompt();

    /// @brief Builds the prompt text, e.g. `127.0.0.1:6379[2]> `.
    /// @return The prompt string.
    std::string Prompt() const;

    Options options_;        ///< User's command-line options.
    ClientHandler handler_;  ///< Encodes, sends, receives and decodes.
};

} // namespace cli
