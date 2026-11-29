
#include "net.hpp"

#include <atomic>
#include <iostream>
#include <string>
#include <thread>

constexpr const char* PORT = "6000";

std::atomic<bool> running{true};

void receive_messages(socket_t socket) {
    char buffer[2048];

    while (running) {
        long long received = net::recv_some(
            socket, buffer, sizeof(buffer)
        );

        if (received <= 0) {
            running = false;
            break;
        }

        std::string message(
            buffer, static_cast<size_t>(received)
        );

        std::cout << "\n" << message << std::flush;
    }
}

int main(int argc, char* argv[]) {
    try {
        net::Runtime runtime;

        if (argc < 2) {
            std::cerr << "Usage: chat_client <server-ip>\n";
            std::cerr << "Example: chat_client 127.0.0.1\n";
            return 1;
        }

        net::Socket connection =
            net::tcp_connect(argv[1], PORT);

        std::cout << "Connected to chat server.\n";
        std::cout << "Commands: /nick NAME, /who, /quit\n";

        std::thread receiver(
            receive_messages, connection.get()
        );

        std::string line;

        while (running && std::getline(std::cin, line)) {
            line += '\n';

            if (!net::send_all(
                connection.get(), line.data(), line.size()
            )) {
                running = false;
                break;
            }

            if (line == "/quit\n") {
                running = false;
                break;
            }
        }

        net::shutdown_send(connection.get());

        if (receiver.joinable()) {
            receiver.join();
        }

        std::cout << "\nDisconnected from server.\n";
    }
    catch (const std::exception& e) {
        std::cerr << "Client error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
