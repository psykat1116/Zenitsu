/**
 * @file Session.cpp
 * @brief One-shot and interactive modes of zenitsu-cli. See Session.h.
 */
#include "client/app/Session.h"

#include <iostream>

#include <unistd.h>

#include "client/output/Formatter.h"
#include "client/input/Tokenizer.h"

namespace cli
{

namespace
{

/**
 * @brief Tells whether a command puts the connection into subscribe mode.
 * @param command Upper-case command name.
 * @return true for SUBSCRIBE, PSUBSCRIBE and SSUBSCRIBE.
 */
bool IsSubscribeCommand(const std::string &command)
{
    return command == "SUBSCRIBE" || command == "PSUBSCRIBE" || command == "SSUBSCRIBE";
}

/**
 * @brief Tells whether a reply says "you are now subscribed to 0 channels".
 *
 * The server answers every (P|S)UNSUBSCRIBE with
 * `["unsubscribe", channel, remaining_count]`.
 *
 * @param reply A reply received while in subscribe mode.
 * @return true if it is an unsubscribe reply with a remaining count of 0.
 */
bool IsLastUnsubscribe(const Reply &reply)
{
    if (reply.type != Reply::Type::Array || reply.elements.size() != 3)
        return false;

    const Reply &count = *reply.elements[2];
    if (count.type != Reply::Type::Integer || count.str != "0")
        return false;

    const std::string kind = ToUpper(reply.elements[0]->str);
    return kind == "UNSUBSCRIBE" || kind == "PUNSUBSCRIBE" || kind == "SUNSUBSCRIBE";
}

} // namespace

Session::Session(Options options)
    : options_(std::move(options)), handler_(options_.host, options_.port) {}

int Session::Run()
{
    const bool one_shot = !options_.command.empty();
    const bool interactive = isatty(STDIN_FILENO);

    if (!ConnectAndSetup())
    {
        // At an interactive prompt, keep going so the user can retry
        // once the server is up. Otherwise, fail right away.
        if (one_shot || !interactive)
            return 1;
    }

    return one_shot ? RunOnce() : RunPrompt();
}

bool Session::ConnectAndSetup()
{
    return handler_.Connect() && Setup();
}

bool Session::Setup()
{
    // Sends one command and returns false if the server answers with an error.
    auto run = [&](const std::vector<std::string> &args) {
        auto reply = handler_.Call(args);
        if (reply->type == Reply::Type::Error)
        {
            std::cerr << args[0] << " failed: " << reply->str << "\n";
            return false;
        }
        return true;
    };

    try
    {
        if (!options_.password.empty() && !run({"AUTH", options_.password}))
            return false;
        if (options_.db >= 0 && !run({"SELECT", std::to_string(options_.db)}))
            return false;
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return false;
    }
    return true;
}

void Session::Execute(const std::vector<std::string> &args)
{
    handler_.Send(args); // ClientHandler encodes to RESP and sends

    if (IsSubscribeCommand(ToUpper(args[0])))
    {
        ListenForMessages();
        return;
    }

    std::cout << Format(*handler_.Receive(), options_.raw) << std::endl;
}

void Session::ListenForMessages()
{
    std::cout << "Reading messages... (press Ctrl-C to quit)" << std::endl;
    while (true)
    {
        auto reply = handler_.Receive();
        std::cout << Format(*reply, options_.raw) << std::endl;

        if (IsLastUnsubscribe(*reply))
            return;
    }
}

int Session::RunOnce()
{
    try
    {
        Execute(options_.command);
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        return 1;
    }
    return 0;
}

std::string Session::Prompt() const
{
    if (!handler_.IsConnected())
        return "not connected> ";

    std::string prompt = options_.host + ":" + std::to_string(options_.port);
    if (options_.db > 0)
        prompt += "[" + std::to_string(options_.db) + "]";
    return prompt + "> ";
}

int Session::RunPrompt()
{
    const bool interactive = isatty(STDIN_FILENO);
    std::string line;
    std::vector<std::string> args;

    while (true)
    {
        if (interactive)
            std::cout << Prompt() << std::flush;

        if (!std::getline(std::cin, line))
            break; // Ctrl-D or end of piped input

        // Plain text -> list of words. Encoding to RESP happens in ClientHandler.
        if (!Tokenize(line, args))
        {
            std::cerr << "Invalid argument(s): unbalanced quotes\n";
            continue;
        }
        if (args.empty())
            continue;

        const std::string command = ToUpper(args[0]);
        if (command == "QUIT" || command == "EXIT")
            break;
        if (command == "HELP" && args.size() == 1)
        {
            PrintUsage();
            continue;
        }

        // Reconnect automatically if the server went away earlier.
        if (!handler_.IsConnected() && !ConnectAndSetup())
            continue;

        try
        {
            Execute(args);
        }
        catch (const std::exception &e)
        {
            std::cerr << "Error: " << e.what() << "\n";
            if (!interactive)
                return 1;
        }
    }
    return 0;
}

} // namespace cli
