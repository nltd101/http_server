#include "worker.hpp"


const int PORT = 8080;
const int THREAD_COUNT = std::thread::hardware_concurrency()*3;
using namespace std;


atomic<bool> is_stop=false;

void signalHandler(int signal) {
    if (signal == SIGINT || signal == SIGTERM) {
        is_stop = true;
        std::cout << "\nReceived shutdown signal, stopping gracefully..." << std::endl;
    }
    exit(signal);
}


int create_server(int port) {
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR | SO_REUSEPORT, &opt, sizeof(opt));
    set_nonblocking(listen_fd);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;

    bind(listen_fd, (sockaddr*)&addr, sizeof(addr));
    listen(listen_fd, 1024);

    return listen_fd;
}

int main() {
    int listen_fd = create_server(PORT);

    std::cout << "Server running on port " << PORT
              << " with " << THREAD_COUNT << " threads\n";


    std::signal(SIGINT, signalHandler);
    std::signal(SIGTERM, signalHandler);

    std::vector<Worker> workers;
    for (int i = 0; i < THREAD_COUNT; ++i) {
        workers.emplace_back(listen_fd,i);
    }
    for (auto& worker: workers) {
        worker.start();
    }

    thread monitor_thread([&](){
        while  (!is_stop){
            cout<<"---- report------"<<endl;;
            for (int i = 0; i < workers.size(); i++ ){
                cout<<"id Worker = "<<workers[i].id<<", "<<workers[i].buildReport()<<endl;
            }
            this_thread::sleep_for(std::chrono::minutes(1));
        };
    });
    monitor_thread.join();
    for (auto& worker: workers) {
        worker.join();
    }

    close(listen_fd);
}
