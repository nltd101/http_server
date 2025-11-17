#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/sendfile.h>

#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include <mutex>
#include <errno.h>

const int PORT = 8080;
const int MAX_EVENTS = 10240;
const int BUFFER_SIZE = 4096;
const int THREAD_COUNT = 4;

using Clock = std::chrono::high_resolution_clock;
using TimePoint = std::chrono::time_point<Clock>;

struct Client {
    int fd;
    TimePoint start_time;
    std::string request;      // accumulated request data
    std::string out_buf;      // data waiting to be written
    size_t out_offset = 0;    // write offset into out_buf
};

// Preloaded static files (immutable after preload)
static std::unordered_map<std::string, std::string> static_files;

// Simple route table
std::map<std::string, std::string> route_table = {
    {"/", "static/index.html"}
};

void set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

std::string parse_path(const std::string& request) {
    size_t pos1 = request.find(' ');
    if (pos1 == std::string::npos) return "/";
    size_t pos2 = request.find(' ', pos1 + 1);
    if (pos2 == std::string::npos) return "/";
    std::string path = request.substr(pos1 + 1, pos2 - pos1 -1);
    size_t q = path.find('?');
    if (q != std::string::npos) path = path.substr(0, q);
    return path;
}


// Load file content into cache
std::string get_file_content(const std::string& filename) {
    // Return preloaded file if available
    auto it = static_files.find(filename);
    if (it != static_files.end()) return it->second;

    // Fallback: try to read from disk (not expected for preloaded routes)
    struct stat st;
    if (stat(filename.c_str(), &st) != 0) {
        return "<h1>404 Not Found</h1>";
    }
    std::ifstream file(filename, std::ios::in | std::ios::binary);
    if (!file) return "<h1>404 Not Found</h1>";
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    file.close();
    return content;
}
// Worker thread
void worker(int listen_fd) {
    int epfd = epoll_create1(0);
    epoll_event ev{};
    ev.events = EPOLLIN | EPOLLET;
    ev.data.fd = listen_fd;
    epoll_ctl(epfd, EPOLL_CTL_ADD, listen_fd, &ev);

    std::map<int, Client> clients;
    epoll_event events[MAX_EVENTS];

    while (true) {
        int n = epoll_wait(epfd, events, MAX_EVENTS, -1);
        for (int i = 0; i < n; ++i) {
            int fd = events[i].data.fd;
            uint32_t evs = events[i].events;
            if (fd == listen_fd) {
                while (true) {
                    int client_fd = accept(listen_fd, nullptr, nullptr);
                    if (client_fd < 0) break;
                    set_nonblocking(client_fd);

                    epoll_event ev{};
                    ev.events = EPOLLIN | EPOLLET;
                    ev.data.fd = client_fd;
                    epoll_ctl(epfd, EPOLL_CTL_ADD, client_fd, &ev);

                    clients[client_fd] = Client{client_fd, Clock::now(), std::string(), std::string(), 0};
                }
            } else {
                // Handle EPOLLOUT (continue pending writes)
                if (evs & EPOLLOUT) {
                    auto it = clients.find(fd);
                    if (it == clients.end()) {
                        epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
                        close(fd);
                        continue;
                    }
                    Client &c = it->second;
                    while (c.out_offset < c.out_buf.size()) {
                        ssize_t nw = write(fd, c.out_buf.data() + c.out_offset, c.out_buf.size() - c.out_offset);
                        if (nw > 0) {
                            c.out_offset += nw;
                            continue;
                        } else if (nw == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                            break; // try later
                        } else {
                            // error
                            break;
                        }
                    }
                    if (c.out_offset >= c.out_buf.size()) {
                        // finished sending response
                        auto start = c.start_time;
                        double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                        std::cout << "Client " << fd << " served in " << ms << " ms\n";
                        epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
                        close(fd);
                        clients.erase(it);
                    }
                    continue;
                }

                // EPOLLIN: read until EAGAIN
                auto it = clients.find(fd);
                if (it == clients.end()) {
                    // unknown fd
                    epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
                    close(fd);
                    continue;
                }
                Client &c = it->second;
                bool closed_by_peer = false;
                while (true) {
                    char buffer[BUFFER_SIZE];
                    ssize_t nread = read(fd, buffer, sizeof(buffer));
                    if (nread > 0) {
                        c.request.append(buffer, buffer + nread);
                        continue;
                    } else if (nread == 0) {
                        closed_by_peer = true;
                        break;
                    } else {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) {
                            break; // drained
                        } else {
                            closed_by_peer = true;
                            break;
                        }
                    }
                }

                if (closed_by_peer) {
                    epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
                    close(fd);
                    clients.erase(it);
                    continue;
                }

                // Check if full HTTP header received (simple check)
                if (c.request.find("\r\n\r\n") == std::string::npos) {
                    // wait for more data
                    continue;
                }

                std::string path = parse_path(c.request);
                std::string filename = "static/404.html";
                if (route_table.count(path)) filename = route_table[path];
                std::string content = get_file_content(filename);

                std::string header =
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Length: " + std::to_string(content.size()) + "\r\n"
                    "Content-Type: text/html\r\n"
                    "Connection: close\r\n\r\n";

                // Prepare output buffer
                c.out_buf.clear();
                c.out_buf.reserve(header.size() + content.size());
                c.out_buf.append(header);
                c.out_buf.append(content);
                c.out_offset = 0;

                // Try to write immediately
                while (c.out_offset < c.out_buf.size()) {
                    ssize_t nw = write(fd, c.out_buf.data() + c.out_offset, c.out_buf.size() - c.out_offset);
                    if (nw > 0) {
                        c.out_offset += nw;
                        continue;
                    } else if (nw == -1 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                        // need to wait for EPOLLOUT
                        epoll_event mod{};
                        mod.events = EPOLLIN | EPOLLET | EPOLLOUT;
                        mod.data.fd = fd;
                        epoll_ctl(epfd, EPOLL_CTL_MOD, fd, &mod);
                        break;
                    } else {
                        // error
                        break;
                    }
                }

                if (c.out_offset >= c.out_buf.size()) {
                    auto start = c.start_time;
                    double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                    std::cout << "Client " << fd << " served in " << ms << " ms\n";
                    epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
                    close(fd);
                    clients.erase(it);
                }
            }
        }
    }
}

int main() {
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) {
        perror("socket");
        return 1;
    }

    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR | SO_REUSEPORT, &opt, sizeof(opt));
    set_nonblocking(listen_fd);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(PORT);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(listen_fd, (sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind");
        return 1;
    }

    if (listen(listen_fd, 10000) < 0) {
        perror("listen");
        return 1;
    }

    // Preload static files into memory before spawning workers
    auto preload = [&](const std::map<std::string, std::string>& routes) {
        for (auto &p : routes) {
            const std::string &path = p.second;
            std::ifstream file(path, std::ios::in | std::ios::binary);
            if (!file) {
                static_files[path] = "<h1>404 Not Found</h1>";
                continue;
            }
            std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
            static_files[path] = std::move(content);
            file.close();
        }
        // ensure 404 exists
        if (!static_files.count("static/404.html")) {
            std::ifstream f("static/404.html", std::ios::in | std::ios::binary);
            if (f) static_files["static/404.html"] = std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            else static_files["static/404.html"] = "<h1>404 Not Found</h1>";
        }
    };

    preload(route_table);

    std::cout << "Server running on port " << PORT << " with " << THREAD_COUNT << " threads\n";

    std::vector<std::thread> threads;
    for (int i = 0; i < THREAD_COUNT; ++i) {
        threads.emplace_back(worker, listen_fd);
    }

    for (auto& t : threads) t.join();
    close(listen_fd);
}
