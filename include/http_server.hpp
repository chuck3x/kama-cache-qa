#pragma once

#include "http_protocol.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace kamacache {

using RequestHandler = std::function<HttpResponse(const HttpRequest&)>;

class HttpServer {
public:
    HttpServer(std::string host,
               uint16_t port,
               size_t worker_threads,
               size_t max_queue_size,
               RequestHandler handler);

    ~HttpServer();

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    // Binds and starts accepting connections in background threads.
    bool start();

    // Stops accepting, drains pending workers, and joins all threads.
    void stop();

    uint16_t bound_port() const { return bound_port_.load(); }
    bool is_running() const { return running_.load(); }

private:
    void accept_loop();
    void worker_loop();
    void handle_client(int client_fd);
    static void send_all(int fd, const std::string& data);

    std::string host_;
    uint16_t port_;
    std::atomic<uint16_t> bound_port_{0};
    size_t worker_threads_;
    size_t max_queue_size_;
    RequestHandler handler_;

    int listen_fd_ = -1;
    std::atomic<bool> running_{false};

    std::thread accept_thread_;
    std::vector<std::thread> workers_;

    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::queue<int> client_queue_;
};

} // namespace kamacache
