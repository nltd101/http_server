#include <curl/curl.h>
#include <chrono>
#include <iostream>
#include <vector>
#include <string>
#include <map>

size_t write_callback(void* contents, size_t size, size_t nmemb, void* userp) {
    return size * nmemb; // ignore body
}

struct Request {
    CURL* handle;
    double start_time;
};

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cout << "Usage: ./multi_loadtest <url> <num_requests>\n";
        return 1;
    }

    std::string url = argv[1];
    int num_requests = std::stoi(argv[2]);

    curl_global_init(CURL_GLOBAL_ALL);

    CURLM* multi_handle = curl_multi_init();
    std::vector<Request> requests;

    // Initialize handles
    for (int i = 0; i < num_requests; ++i) {
        CURL* curl = curl_easy_init();
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

        requests.push_back({curl, 0.0});
        curl_multi_add_handle(multi_handle, curl);
    }

    // Start all requests at the same time
    int still_running = 0;
    for (auto& req : requests) {
        req.start_time = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    }

    curl_multi_perform(multi_handle, &still_running);

    while (still_running) {
        int numfds;
        CURLMcode mc = curl_multi_wait(multi_handle, nullptr, 0, 1000, &numfds);
        if (mc != CURLM_OK) {
            std::cerr << "curl_multi_wait() failed\n";
            break;
        }
        curl_multi_perform(multi_handle, &still_running);
    }

    // Collect response times
    std::vector<double> times;
    times.reserve(num_requests);

    CURLMsg* msg;
    int msgs_left;
    while ((msg = curl_multi_info_read(multi_handle, &msgs_left))) {
        if (msg->msg == CURLMSG_DONE) {
            CURL* curl = msg->easy_handle;
            double total_time;
            curl_easy_getinfo(curl, CURLINFO_TOTAL_TIME, &total_time);
            times.push_back(total_time * 1000.0); // seconds → ms
            curl_multi_remove_handle(multi_handle, curl);
            curl_easy_cleanup(curl);
        }
    }

    // Compute average
    double sum = 0;
    for (auto t : times) sum += t;
    double avg = times.empty() ? 0 : sum / times.size();

    std::cout << "Completed " << times.size() << " requests.\n";
    std::cout << "Average response time: " << avg << " ms\n";

    curl_multi_cleanup(multi_handle);
    curl_global_cleanup();
}
