
#include "net.hpp"

#include <algorithm>
#include <iostream>
#include <string>
#include <vector>

constexpr int MAX_CLIENTS = 60;
constexpr int MAX_LINE = 1024;
constexpr const char* PORT = "6000";

struct Client {
    net::Socket socket;
    std::string name;
    std::string input;

    Client(net::Socket s, std::string n)
        : socket(std::move(s)), name(std::move(n)) {}
};

bool send_text(socket_t socket, const std::string& text) {
    return net::send_all(socket, text.data(), text.size());
}

void send_to(Client& client, const std::string& text) {
    send_text(client.socket.get(), text);
}

void broadcast(const std::vector<Client>& clients,
               const std::string& message, int except = -1) {
    for (int i = 0; i < static_cast<int>(clients.size()); ++i) {
        if (i != except) {
            send_text(clients[i].socket.get(), message);
        }
    }
}

bool valid_name(const std::string& name) {
    if (name.empty() || name.size() > 16)
        return false;

    for (unsigned char ch : name) {
        if (!((ch >= 'a' && ch <= 'z') ||
              (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') ||
              ch == '_')) {
            return false;
        }
    }

    return true;
}

bool name_exists(const std::vector<Client>& clients,
                 const std::string& name, int except = -1) {
    for (int i = 0; i < static_cast<int>(clients.size()); ++i) {
        if (i != except && clients[i].name == name)
            return true;
    }
    return false;
}

void remove_client(std::vector<Client>& clients, int index) {
    std::string old_name = clients[index].name;

    std::cout << old_name << " disconnected.\n";

    clients.erase(clients.begin() + index);

    broadcast(clients, "* " + old_name + " left the chat.\n");
}

bool handle_line(std::vector<Client>& clients,
                 int index, const std::string& line) {
    Client& client = clients[index];

    if (line.empty())
        return true;

    // /quit command
    if (line == "/quit") {
        return false;
    }

    // /who command
    if (line == "/who") {
        std::string response = "Connected users:\n";

        for (const Client& c : clients) {
            response += c.name + "\n";
        }

        send_to(client, response);
        return true;
    }

    // /nick NAME command
    if (line.rfind("/nick ", 0) == 0) {
        std::string new_name = line.substr(6);

        if (!valid_name(new_name)) {
            send_to(client,
                "Invalid name. Use 1-16 letters, digits or underscores.\n");
            return true;
        }

        if (name_exists(clients, new_name, index)) {
            send_to(client, "That name is already in use.\n");
            return true;
        }

        std::string old_name = client.name;
        client.name = new_name;

        send_to(client, "Your name is now " + new_name + ".\n");

        broadcast(clients,
            "* " + old_name + " is now known as " + new_name + ".\n",
            index);

        return true;
    }

    // Ordinary chat message
    broadcast(clients, client.name + ": " + line + "\n", index);

    return true;
}

int main() {
    try {
        net::Runtime runtime;

        net::Socket server = net::tcp_listen(PORT, MAX_CLIENTS);

        std::vector<Client> clients;
        int next_user_id = 1;

        std::cout << "Chat server started on port "
                  << PORT << ".\n";

        while (true) {
            fd_set read_set;
            FD_ZERO(&read_set);

            FD_SET(server.get(), &read_set);

            for (const Client& client : clients) {
                FD_SET(client.socket.get(), &read_set);
            }

            // FD_SETSIZE works for both Windows and Linux here.
            int ready = select(FD_SETSIZE, &read_set,
                               nullptr, nullptr, nullptr);

            if (ready < 0) {
                net::fail("select");
            }

            // Check for a new connection
            if (FD_ISSET(server.get(), &read_set)) {
                sockaddr_in address{};
                sock_len address_length = sizeof(address);

                socket_t accepted = accept(
                    server.get(),
                    reinterpret_cast<sockaddr*>(&address),
                    &address_length
                );

                if (accepted != INVALID_SOCK) {
                    if (clients.size() >= MAX_CLIENTS) {
                        net::send_all(
                            accepted,
                            "Server is full.\n",
                            17
                        );
                        net::close_socket(accepted);
                    } else {
                        std::string username;

                        do {
                            username = "user" +
                                std::to_string(next_user_id++);
                        } while (name_exists(clients, username));

                        clients.emplace_back(
                            net::Socket(accepted), username
                        );

                        std::cout << username << " connected.\n";

                        send_to(clients.back(),
                            "Welcome! Your name is " +
                            username + ".\n");

                        broadcast(clients,
                            "* " + username + " joined the chat.\n",
                            static_cast<int>(clients.size()) - 1);
                    }
                }
            }

            // Check messages from connected clients
            for (int i = 0; i < static_cast<int>(clients.size()); ) {
                if (!FD_ISSET(clients[i].socket.get(), &read_set)) {
                    ++i;
                    continue;
                }

                char buffer[2048];

                long long received = net::recv_some(
                    clients[i].socket.get(),
                    buffer,
                    sizeof(buffer)
                );

                if (received <= 0) {
                    remove_client(clients, i);
                    continue;
                }

                clients[i].input.append(buffer,
                    static_cast<size_t>(received));

                bool disconnect = false;

                // Process every complete line
                while (true) {
                    size_t newline =
                        clients[i].input.find('\n');

                    if (newline == std::string::npos) {
                        if (clients[i].input.size() > MAX_LINE)
                            disconnect = true;
                        break;
                    }

                    if (newline > MAX_LINE) {
                        disconnect = true;
                        break;
                    }

                    std::string line =
                        clients[i].input.substr(0, newline);

                    clients[i].input.erase(0, newline + 1);

                    // Accept both LF and CRLF
                    if (!line.empty() && line.back() == '\r')
                        line.pop_back();

                    if (!handle_line(clients, i, line)) {
                        disconnect = true;
                        break;
                    }
                }

                if (disconnect) {
                    remove_client(clients, i);
                } else {
                    ++i;
                }
            }
        }
    }
    catch (const std::exception& e) {
        std::cerr << "Server error: " << e.what() << "\n";
        return 1;
    }

    return 0;
}
