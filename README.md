# C++ Mini Project

A high-performance HTTP static file server in C++ using epoll (edge-triggered) and non-blocking I/O. Built to explore event-driven architecture and high-concurrency patterns.

## Features

- **Epoll + Non-blocking I/O**: Edge-triggered mode with proper EAGAIN handling
- **Multi-threaded**: Worker threads with independent epoll instances
- **Memory-cached files**: Static content preloaded to eliminate disk I/O
- **High throughput**: Handles 10k+ concurrent connections efficiently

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
dat@DESKTOP-KA56882:/mnt/d/project/simple_http$ wrk -t4 -c10000 -d3s http://127.0.0.1:8080/api/test
Running 10s test @ http://127.0.0.1:8080/api/test
  4 threads and 10000 connections
  Thread Stats   Avg      Stdev     Max   +/- Stdev
    Latency    69.76ms   28.19ms 258.44ms   76.35%
    Req/Sec    19.28k     5.47k   39.52k    81.91%
  710,791 requests in 10.13s, 25.76MB read
Requests/sec:  70,168.06
Transfer/sec:      2.54MB
```

## Architecture Highlights

- **Event Loop**: Each worker runs dedicated epoll instance for load distribution
- **Zero-copy**: Files loaded once at startup, shared read-only across workers
- **Partial I/O**: Handles incomplete reads/writes with EPOLLOUT scheduling

