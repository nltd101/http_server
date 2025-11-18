#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sendfile.h>
#include <unistd.h>
#include "timer.h"
#include <errno.h>

#include <cstring>
#include <iostream>
#include <sstream>
#include <map>
#include <string>
#include <thread>
#include <atomic>
#include <vector>
#include <chrono>
#include <csignal>


const int MAX_EVENTS = 16384;
const int BUFFER_SIZE = 4096;

struct Client {
    std::string request;
    std::string header;
    size_t header_sent = 0;
    int file_fd = -1;
    off_t file_offset = 0;
    size_t file_size = 0;
    Timer timer;
    std::string body = "";
    size_t body_sent = 0;
};

std::string parse_path(const std::string& request) {
    size_t pos1 = request.find(' ');
    if (pos1 == std::string::npos) return "/";
    size_t pos2 = request.find(' ', pos1 + 1);
    if (pos2 == std::string::npos) return "/";
    return request.substr(pos1 + 1, pos2 - pos1 - 1);
}

void set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}



class Worker  {
    int listen_fd;
    long long sum_latency = 0;
    int count_latency = 0;

public:
    void start() { t = std::thread(&Worker::run, this); }
    void join() { if (t.joinable()) t.join(); }

    int id;
    Worker(int fd, int id) : listen_fd(fd), id(id) {}
    std::string buildReport() {
        float avg;
        
        if (count_latency == 0) {
            avg= 0;
        }
        else {
            avg = 1.0*sum_latency/(count_latency);
        }
     
        std::ostringstream oss;
        oss << "Average latency: " << avg/1000 << " ms, "
            << "samples counted: " << count_latency;
        sum_latency = 0;
        count_latency = 0;
        return oss.str();
    }
private:

    std::thread t;
    std::map<int, Client> clients;
    
    void handle_write(int epfd, int fd, Client& c) {
        if (!send_header(fd, c)) {
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                close_client(epfd, fd);
            }
            return;
        }

        if (!c.body.empty()) {
            while (c.body_sent < c.body.size()) {
                ssize_t n = write(fd, c.body.data() + c.body_sent, 
                                c.body.size() - c.body_sent);
                if (n > 0) {
                    c.body_sent += n;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    return;
                } else {
                    close_client(epfd, fd);
                    return;
                }
            }
            close_client(epfd, fd);
            return;
        }

        if (c.file_fd >= 0) {
            if (send_file(fd, c)) {
                close_client(epfd, fd);
            } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                close_client(epfd, fd);
            }
        }
    }

    void handle_read(int epfd, int fd, Client& c) {
        char buffer[BUFFER_SIZE];
        while (true) {
            ssize_t n = read(fd, buffer, sizeof(buffer));
            if (n > 0) {
                c.request.append(buffer, n);
            } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
                close_client(epfd, fd);
                return;
            } else {
                break;
            }
        }

        if (c.request.find("\r\n\r\n") == std::string::npos) {
            return;
        }

        prepare_response(c);

        if (!send_header(fd, c)) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                epoll_event ev{};
                ev.events = EPOLLIN | EPOLLOUT | EPOLLET;
                ev.data.fd = fd;
                epoll_ctl(epfd, EPOLL_CTL_MOD, fd, &ev);
            } else {
                close_client(epfd, fd);
            }
            return;
        }

        if (!c.body.empty()) {
            while (c.body_sent < c.body.size()) {
                ssize_t n = write(fd, c.body.data() + c.body_sent, 
                                c.body.size() - c.body_sent);
                if (n > 0) {
                    c.body_sent += n;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    epoll_event ev{};
                    ev.events = EPOLLIN | EPOLLOUT | EPOLLET;
                    ev.data.fd = fd;
                    epoll_ctl(epfd, EPOLL_CTL_MOD, fd, &ev);
                    return;
                } else {
                    close_client(epfd, fd);
                    return;
                }
            }
            close_client(epfd, fd);
        } else if (c.file_fd >= 0) {
            if (send_file(fd, c)) {
                close_client(epfd, fd);
            } else {
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    epoll_event ev{};
                    ev.events = EPOLLIN | EPOLLOUT | EPOLLET;
                    ev.data.fd = fd;
                    epoll_ctl(epfd, EPOLL_CTL_MOD, fd, &ev);
                } else {
                    close_client(epfd, fd);
                }
            }
        }
    }

    void accept_clients(int epfd, int listen_fd) {
        while (true) {
            int client_fd = accept(listen_fd, nullptr, nullptr);
            if (client_fd < 0) break;
            set_nonblocking(client_fd);
            epoll_event ev{};
            ev.events = EPOLLIN | EPOLLET;
            ev.data.fd = client_fd;
            epoll_ctl(epfd, EPOLL_CTL_ADD, client_fd, &ev);
            clients[client_fd] = Client{};
        }
    }

    void close_client(int epfd, int fd) {
        auto it = clients.find(fd);
        if (it != clients.end() && it->second.file_fd >= 0) {
            close(it->second.file_fd);
        }
        epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
        close(fd);
        if ((it->second.file_fd==-1 && it->second.file_size == it->second.file_offset)||(it->second.body.size()==it->second.body_sent)) {
            sum_latency += it->second.timer.elapsedUs();
            count_latency += 1;
        }
        clients.erase(fd);
    }

    bool send_header(int fd, Client& c) {
        while (c.header_sent < c.header.size()) {
            ssize_t n = write(fd, c.header.data() + c.header_sent, c.header.size() - c.header_sent);
            if (n > 0) {
                c.header_sent += n;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return false;
            } else {
                return false;
            }
        }
        return true;
    }

    bool send_file(int fd, Client& c) {
        size_t remaining = c.file_size - c.file_offset;
        while (remaining > 0) {
            ssize_t sent = sendfile(fd, c.file_fd, &c.file_offset, remaining);
            if (sent > 0) {
                remaining -= sent;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return false;
            } else {
                return false;
            }
        }
        return true;
    }


    void prepare_response(Client& c) {
        std::string path = parse_path(c.request);
        if (path=="/api/test") {
            std::string post_body = "";
           
            // c.body = R"({"status":"success"})";

            
            c.header = "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
            c.header_sent = 0;
            c.body_sent = 0;
            c.file_fd = -1;
            return;
        }
        std::string method = c.request.substr(0, c.request.find(' '));
        if (method == "POST" || (path.size() >= 5 && path.substr(0,5)=="/api/")) {
            / size_t body_pos = c.request.find("\r\n\r\n");
            std::string post_body =  (body_pos != std::string::npos) ? 
                                     c.request.substr(body_pos + 4) : "";
            
            c.body = R"({"status":"success","data":")" + post_body + R"("})";;

            
            c.header = "HTTP/1.1 200 OK\r\n"
                    "Content-Type: application/json\r\n"
                    "Content-Length: " + std::to_string(c.body.size()) + 
                    "\r\n\r\n";
            c.header_sent = 0;
            c.body_sent = 0;
            c.file_fd = -1;
            return;
        } else {
            std::string filename = "src/static" + (path == "/" ? "/index.html" : path);

            struct stat st;
            if (stat(filename.c_str(), &st) != 0) {
                filename = "static/404.html";
                stat(filename.c_str(), &st);
            }

            c.file_fd = open(filename.c_str(), O_RDONLY);
            c.file_size = st.st_size;
            c.file_offset = 0;

            c.header = "HTTP/1.1 200 OK\r\nContent-Length: " +
                    std::to_string(st.st_size) + "\r\n\r\n";
            c.header_sent = 0;
        }
    }

    void run() {
        int epfd = epoll_create1(0);
        if (epfd < 0) { perror("epoll_create1"); return; }

        epoll_event ev{};
        ev.events = EPOLLIN | EPOLLET;
        ev.data.fd = listen_fd;
        if (epoll_ctl(epfd, EPOLL_CTL_ADD, listen_fd, &ev) < 0) {
            perror("epoll_ctl listen_fd"); return;
        }


        epoll_event events[1024];

        while (true) {
            int n = epoll_wait(epfd, events, 1024, -1);
            if (n < 0) {
                perror("epoll_wait");
                continue;
            }
            for (int i = 0; i < n; ++i) {
                int fd = events[i].data.fd;
                uint32_t evs = events[i].events;

                if (fd == listen_fd) {
                    accept_clients(epfd, listen_fd);
                    continue;
                }

                auto it = clients.find(fd);
                if (it == clients.end()) {
                    epoll_ctl(epfd, EPOLL_CTL_DEL, fd, nullptr);
                    close(fd);
                    continue;
                }

                if (evs & EPOLLOUT) handle_write(epfd, fd, it->second);
                if (evs & EPOLLIN) handle_read(epfd, fd, it->second);
            }
        }
    }
};

