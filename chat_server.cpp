// chat_server.cpp - Multi-user TCP chat server using select()
#include <algorithm>
#include <cctype>
#include <iostream>
#include <map>
#include <string>
#include <vector>
#include "net.hpp"

namespace {
constexpr size_t MAX_CLIENTS = 60;
constexpr size_t MAX_LINE = 1024;

struct Client {
    net::Socket sock;
    std::string name;
    std::string inbuf;
    std::string outbuf;
};

bool valid_nick(const std::string& name) {
    if (name.empty() || name.size() > 16) return false;
    return std::all_of(name.begin(), name.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_';
    });
}

void send_line(Client& c, const std::string& line) {
    std::string msg = line + "\n";
    net::send_all(c.sock.get(), msg.data(), msg.size());
}

void broadcast(std::map<socket_t, Client>& clients, const std::string& line,
               socket_t exclude_fd = INVALID_SOCK) {
    for (auto& kv : clients) {
        if (kv.first == exclude_fd) continue;
        send_line(kv.second, line);
    }
}

std::string make_default_name(int& next_id, const std::map<socket_t, Client>& clients) {
    for (;;) {
        std::string candidate = "user" + std::to_string(next_id++);
        bool taken = false;
        for (const auto& kv : clients) {
            if (kv.second.name == candidate) {
                taken = true;
                break;
            }
        }
        if (!taken) return candidate;
    }
}

void remove_client(std::map<socket_t, Client>& clients, socket_t fd, bool announce = true) {
    auto it = clients.find(fd);
    if (it == clients.end()) return;
    std::string left_name = it->second.name;
    clients.erase(it);
    if (announce && !left_name.empty()) {
        broadcast(clients, left_name + " left");
    }
}

void handle_line(std::map<socket_t, Client>& clients, socket_t fd,
                 const std::string& raw_line, bool& should_close) {
    should_close = false;
    auto it = clients.find(fd);
    if (it == clients.end()) return;
    Client& c = it->second;

    std::string line = raw_line;
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }

    if (line == "/quit") {
        should_close = true;
        return;
    }

    if (line == "/who") {
        std::string list = "Users:";
        for (const auto& kv : clients) {
            list += " " + kv.second.name;
        }
        send_line(c, list);
        return;
    }

    if (line.rfind("/nick", 0) == 0 && (line.size() == 5 || line[5] == ' ')) {
        std::string new_name = (line.size() > 6) ? line.substr(6) : "";
        while (!new_name.empty() && new_name.front() == ' ') new_name.erase(new_name.begin());
        while (!new_name.empty() && new_name.back() == ' ') new_name.pop_back();

        if (!valid_nick(new_name)) {
            send_line(c, "Error: invalid name (use 1-16 letters, digits, or _)");
            return;
        }
        for (const auto& kv : clients) {
            if (kv.first != fd && kv.second.name == new_name) {
                send_line(c, "Error: that name is in use");
                return;
            }
        }
        std::string old_name = c.name;
        c.name = new_name;
        broadcast(clients, old_name + " is now " + new_name);
        return;
    }

    if (line.rfind('/', 0) == 0) {
        send_line(c, "Error: unknown command");
        return;
    }

    if (!line.empty()) {
        broadcast(clients, c.name + ": " + line, fd);
    }
}
} // namespace

int main(int argc, char** argv) {
    const char* port = (argc > 1) ? argv[1] : "6000";
    try {
        net::Runtime runtime;
        net::Socket listener = net::tcp_listen(port);
        std::map<socket_t, Client> clients;
        int next_id = 1;

        std::cout << "Chat server listening on port " << port << "\n";

        for (;;) {
            fd_set readfds;
            FD_ZERO(&readfds);
            FD_SET(listener.get(), &readfds);
            socket_t max_fd = listener.get();

            for (const auto& kv : clients) {
                FD_SET(kv.first, &readfds);
                if (kv.first > max_fd) max_fd = kv.first;
            }

            int ready = select(static_cast<int>(max_fd) + 1, &readfds, nullptr, nullptr, nullptr);
            if (ready < 0) {
                int err = net::last_error();
#ifdef _WIN32
                if (err == WSAEINTR) continue;
#else
                if (err == EINTR) continue;
#endif
                net::fail_with("select", err);
            }

            if (FD_ISSET(listener.get(), &readfds)) {
                net::Socket ns(accept(listener.get(), nullptr, nullptr));
                if (ns.valid()) {
                    if (clients.size() >= MAX_CLIENTS) {
                        const char* full_msg = "Error: server is full\n";
                        net::send_all(ns.get(), full_msg, std::strlen(full_msg));
                    } else {
                        socket_t cfd = ns.get();
                        std::string uname = make_default_name(next_id, clients);
                        Client cl;
                        cl.sock = std::move(ns);
                        cl.name = uname;
                        clients[cfd] = std::move(cl);
                        send_line(clients[cfd], "Welcome " + uname);
                        broadcast(clients, uname + " joined", cfd);
                    }
                }
            }

            std::vector<socket_t> to_remove;
            for (auto& kv : clients) {
                socket_t cfd = kv.first;
                if (!FD_ISSET(cfd, &readfds)) continue;

                char buf[1024];
                long long n = net::recv_some(cfd, buf, sizeof buf);
                if (n <= 0) {
                    to_remove.push_back(cfd);
                    continue;
                }

                kv.second.inbuf.append(buf, static_cast<size_t>(n));
                bool closed = false;
                size_t pos;
                while ((pos = kv.second.inbuf.find('\n')) != std::string::npos) {
                    std::string one_line = kv.second.inbuf.substr(0, pos);
                    kv.second.inbuf.erase(0, pos + 1);
                    if (one_line.size() > MAX_LINE) {
                        send_line(kv.second, "Error: line too long");
                        closed = true;
                        break;
                    }
                    handle_line(clients, cfd, one_line, closed);
                    if (closed) break;
                }
                if (closed) {
                    to_remove.push_back(cfd);
                }
            }

            for (socket_t fd : to_remove) {
                remove_client(clients, fd, true);
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
