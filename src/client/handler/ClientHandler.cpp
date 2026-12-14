/**
 * @file ClientHandler.cpp
 * @brief Encode -> send and receive -> decode for zenitsu-cli. See ClientHandler.h.
 */
#include "client/handler/ClientHandler.h"

namespace cli
{

ClientHandler::ClientHandler(std::string host, int port) : connection_(std::move(host), port) {}

bool ClientHandler::Connect()
{
    decoder_.Reset(); // bytes from an old connection are useless now
    return connection_.Connect();
}

bool ClientHandler::IsConnected() const { return connection_.IsConnected(); }

void ClientHandler::Send(const std::vector<std::string> &args)
{
    connection_.Send(EncodeCommand(args));
}

std::unique_ptr<Reply> ClientHandler::Receive()
{
    // Keep reading until the decoder has one whole reply.
    while (true)
    {
        if (auto reply = decoder_.Next())
            return reply;

        std::string bytes;
        connection_.Receive(bytes);
        decoder_.Feed(bytes);
    }
}

std::unique_ptr<Reply> ClientHandler::Call(const std::vector<std::string> &args)
{
    Send(args);
    return Receive();
}

} // namespace cli
