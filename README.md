# Description

A high-performance HTTP static file server in C++ using epoll (edge-triggered) and non-blocking I/O. Built to explore event-driven architecture and high-concurrency patterns.

## Features

- **Epoll + Non-blocking I/O**: Edge-triggered mode with proper EAGAIN handling
- **Multi-threaded**: Worker threads with independent epoll instances

## Quick Start

### Build
```bash
g++ -std=c++17 src/main.cpp -O2 -pthread -o simple_http
```

### Run
```bash
./simple_http
```

Server listens on **port 8080**.

## Project Structure

```
src/
├── main.cpp       # Server setup and worker management
├── worker.hpp     # Epoll event loop and HTTP handling
├── timer.h        # Latency measurement utilities
└── static/        # Static files (index.html, 404.html, etc.)
```

## Performance Tuning

For high-concurrency testing:

```bash
ulimit -n 200000
```

Optional kernel tuning in `/etc/sysctl.conf`:

```conf
net.core.somaxconn = 65535
fs.file-max = 500000
```

## Benchmark

Using [wrk](https://github.com/wg/wrk):

```bash
wrk -t4 -c10000 -d3s http://127.0.0.1:8080/api/test
```

### Sample Results

**Test Environment**: WSL, 4 CPU cores, 4GB RAM

```bash
~$ wrk -t8 -c2000 -d30s --latency http://127.0.0.1:8080/api/test
Running 30s test @ http://127.0.0.1:8080/api/test
  8 threads and 2000 connections
  Thread Stats   Avg      Stdev     Max   +/- Stdev
    Latency    10.95ms    4.14ms  37.39ms   68.19%
    Req/Sec    13.34k     0.86k   26.05k    75.62%
  Latency Distribution
     50%    8.76ms
     75%   15.01ms
     90%   16.43ms
     99%   20.80ms
  3189001 requests in 30.10s, 115.57MB read
Requests/sec: 105937.91
Transfer/sec:      3.84MB
```

## Architecture Highlights

- **Event Loop**: Each worker runs dedicated epoll instance for load distribution
- **Zero-copy**: Files loaded once at startup, shared read-only across workers
- **Partial I/O**: Handles incomplete reads/writes with EPOLLOUT scheduling

