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

const int PORT = 8080;
const int MAX_EVENTS = 10240;
const int BUFFER_SIZE = 4096;
const int THREAD_COUNT = 4;

using Clock = std::chrono::high_resolution_clock;
using TimePoint = std::chrono::time_point<Clock>;

struct Client {
    int fd;
    TimePoint start_time;
};
struct CachedFile {
    std::string content;
    time_t mtime;
};

// File cache
std::unordered_map<std::string, CachedFile> file_cache;
std::mutex cache_mtx;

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
    struct stat st;
    if (stat(filename.c_str(), &st) != 0) {
        // File not found
        return "<h1>404 Not Found</h1>";
    }

    time_t file_mtime = st.st_mtime;

    {
        std::lock_guard<std::mutex> lock(cache_mtx);
        auto it = file_cache.find(filename);
        if (it != file_cache.end() && it->second.mtime == file_mtime) {
            // Cache valid
            return it->second.content;
        }
    }

    // Load file from disk
    std::ifstream file(filename, std::ios::in | std::ios::binary);
    if (!file) {
        return "<h1>404 Not Found</h1>";
    }

    std::string content((std::istreambuf_iterator<char>(file)),
                         std::istreambuf_iterator<char>());
    file.close();

    // Update cache
    {
        std::lock_guard<std::mutex> lock(cache_mtx);
        file_cache[filename] = CachedFile{content, file_mtime};
    }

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
            if (fd == listen_fd) {
                while (true) {
                    int client_fd = accept(listen_fd, nullptr, nullptr);
                    if (client_fd < 0) break;
                    set_nonblocking(client_fd);

                    epoll_event ev{};
                    ev.events = EPOLLIN | EPOLLET;
                    ev.data.fd = client_fd;
                    epoll_ctl(epfd, EPOLL_CTL_ADD, client_fd, &ev);

                    clients[client_fd] = Client{client_fd, Clock::now()};
                }
            } else {
                char buffer[BUFFER_SIZE];
                ssize_t nread = read(fd, buffer, sizeof(buffer));
                if (nread <= 0) {
                    close(fd);
                    clients.erase(fd);
                    continue;
                }

                std::string request(buffer, buffer + nread);
                std::string path = parse_path(request);

                std::string filename = "static/404.html";
                if (route_table.count(path)) filename = route_table[path];

                std::string content = get_file_content(filename);

                std::string header =
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Length: " + std::to_string(content.size()) + "\r\n"
                    "Content-Type: text/html\r\n"
                    "Connection: close\r\n\r\n";

                write(fd, header.c_str(), header.size());
                write(fd, content.c_str(), content.size());

                auto start = clients[fd].start_time;
                double ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
                std::cout << "Client " << fd << " served in " << ms << " ms\n";

                close(fd);
                clients.erase(fd);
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

    std::cout << "Server running on port " << PORT << " with " << THREAD_COUNT << " threads\n";

    std::vector<std::thread> threads;
    for (int i = 0; i < THREAD_COUNT; ++i) {
        threads.emplace_back(worker, listen_fd);
    }

    for (auto& t : threads) t.join();
    close(listen_fd);
}
