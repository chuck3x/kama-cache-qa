#include "http_server.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <iostream>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace kamacache {

HttpServer::HttpServer(std::string host,
                       uint16_t port,
                       size_t worker_threads,
                       size_t max_queue_size,
                       RequestHandler handler)
    : host_(std::move(host)),
      port_(port),
      worker_threads_(worker_threads == 0 ? 1 : worker_threads),
      max_queue_size_(max_queue_size == 0 ? 64 : max_queue_size),
      handler_(std::move(handler)) {}

HttpServer::~HttpServer() {
    stop();
}

bool HttpServer::start() {
    if (running_.load()) {
        return false;
    }

    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
        std::cerr << "socket() failed: " << std::strerror(errno) << '\n';
        return false;
    }

    int opt = 1;
    if (::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        std::cerr << "setsockopt(SO_REUSEADDR) failed: " << std::strerror(errno) << '\n';
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    if (host_.empty() || host_ == "0.0.0.0") {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (::inet_pton(AF_INET, host_.c_str(), &addr.sin_addr) <= 0) {
        std::cerr << "invalid host address: " << host_ << '\n';
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::cerr << "bind() failed: " << std::strerror(errno) << '\n';
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    if (::listen(listen_fd_, 128) < 0) {
        std::cerr << "listen() failed: " << std::strerror(errno) << '\n';
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    sockaddr_in actual{};
    socklen_t actual_len = sizeof(actual);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&actual), &actual_len) == 0) {
        bound_port_.store(ntohs(actual.sin_port));
    } else {
        bound_port_.store(port_);
    }

    running_.store(true);
    workers_.reserve(worker_threads_);
    for (size_t i = 0; i < worker_threads_; ++i) {
        workers_.emplace_back([this]() { worker_loop(); });
    }
    accept_thread_ = std::thread([this]() { accept_loop(); });
    return true;
}

void HttpServer::stop() {
    bool expected = true;
    if (!running_.compare_exchange_strong(expected, false)) {
        return;
    }

    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }

    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        queue_cv_.notify_all();
    }
    for (auto& t : workers_) {
        if (t.joinable()) {
            t.join();
        }
    }
    workers_.clear();

    // Drain any queued descriptors that never got picked up.
    std::lock_guard<std::mutex> lock(queue_mutex_);
    while (!client_queue_.empty()) {
        ::close(client_queue_.front());
        client_queue_.pop();
    }

    if (listen_fd_ >= 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
}

void HttpServer::accept_loop() {
    while (running_.load()) {
        pollfd pfd{};
        pfd.fd = listen_fd_;
        pfd.events = POLLIN;

        const int ret = ::poll(&pfd, 1, 200);
        if (ret < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (ret == 0 || (pfd.revents & POLLIN) == 0) {
            continue;
        }

        sockaddr_in client_addr{};
        socklen_t client_len = sizeof(client_addr);
        const int client_fd = ::accept(listen_fd_, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
        if (client_fd < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
                continue;
            }
            break;
        }

        bool queued = false;
        {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            if (client_queue_.size() < max_queue_size_) {
                client_queue_.push(client_fd);
                queued = true;
            }
        }
        if (queued) {
            queue_cv_.notify_one();
        } else {
            const HttpResponse busy = make_json_error(503, "Service Unavailable", "server busy");
            send_all(client_fd, busy.serialize());
            ::close(client_fd);
        }
    }
}

void HttpServer::worker_loop() {
    while (true) {
        int client_fd = -1;
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            queue_cv_.wait(lock, [this]() { return !running_.load() || !client_queue_.empty(); });
            if (!running_.load() && client_queue_.empty()) {
                return;
            }
            client_fd = client_queue_.front();
            client_queue_.pop();
        }
        handle_client(client_fd);
        ::close(client_fd);
    }
}

void HttpServer::handle_client(int client_fd) {
    timeval tv{};
    tv.tv_sec = 5;
    tv.tv_usec = 0;
    ::setsockopt(client_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(client_fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    std::string buffer;
    buffer.reserve(4096);
    char chunk[4096];

    constexpr size_t kMaxReadBytes = kDefaultMaxHeaderBytes + kDefaultMaxBodyBytes + 64;
    HttpRequest req;

    while (true) {
        const ParseStatus status = parse_http_request(buffer, req);
        if (status == ParseStatus::OK) {
            const HttpResponse resp = handler_(req);
            send_all(client_fd, resp.serialize());
            return;
        }
        if (status == ParseStatus::BAD_REQUEST) {
            send_all(client_fd, make_json_error(400, "Bad Request", "malformed HTTP request").serialize());
            return;
        }
        if (status == ParseStatus::PAYLOAD_TOO_LARGE) {
            send_all(client_fd, make_json_error(413, "Payload Too Large", "request body exceeds limit").serialize());
            return;
        }

        if (buffer.size() >= kMaxReadBytes) {
            send_all(client_fd, make_json_error(413, "Payload Too Large", "request exceeds limit").serialize());
            return;
        }

        const ssize_t n = ::recv(client_fd, chunk, sizeof(chunk), 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return;
        }
        if (n == 0) {
            // Peer closed before sending a complete request.
            if (!buffer.empty()) {
                send_all(client_fd, make_json_error(400, "Bad Request", "incomplete HTTP request").serialize());
            }
            return;
        }
        buffer.append(chunk, static_cast<size_t>(n));
    }
}

void HttpServer::send_all(int fd, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return;
        }
        if (n == 0) {
            return;
        }
        sent += static_cast<size_t>(n);
    }
}

} // namespace kamacache
