#pragma once
#include <chrono>
#include <iostream>
#include <fstream>
#include <string>
#include <unistd.h>

class Timer {
public:
    Timer() ;

    // Reset the timer
    void reset();

    // Get elapsed time in milliseconds
    int elapsedMs() const;

    // Get elapsed time in microseconds
    long long elapsedUs() const;

private:
    std::chrono::high_resolution_clock::time_point m_start;
};

struct ProcessInfo {
    std::string name;
    char state;
    double cpu_percent;
    size_t memory_kb;
};


Timer::Timer() : m_start(std::chrono::high_resolution_clock::now()) {}

    // Reset the timer
void Timer::reset() {
    m_start = std::chrono::high_resolution_clock::now();
}

// Get elapsed time in milliseconds
int Timer::elapsedMs() const {
    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end - m_start);
    return static_cast<int>(duration.count());
}

// Get elapsed time in microseconds
long long Timer::elapsedUs() const {
    auto end = std::chrono::high_resolution_clock::now();
    auto duration = std::chrono::duration_cast<std::chrono::microseconds>(end - m_start);
    return duration.count();
}