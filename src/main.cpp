#include "http_protocol.hpp"
#include "http_server.hpp"
#include "sharded_cache.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_shutdown_requested{false};

void signal_handler(int /*signum*/) {
    g_shutdown_requested.store(true);
}

struct ServerConfig {
    std::string host = "0.0.0.0";
    uint16_t port = 8080;
    std::string policy = "arc";
    size_t capacity = 10000;
    size_t shards = 8;
    size_t threads = 4;
};

void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "  --host <ip>         Bind address (default: 0.0.0.0)\n"
              << "  --port <port>       Listen port (default: 8080)\n"
              << "  --policy <name>     Cache policy: lru | lfu | arc (default: arc)\n"
              << "  --capacity <num>    Total cache entry capacity (default: 10000)\n"
              << "  --shards <num>      Number of lock shards (default: 8)\n"
              << "  --threads <num>     HTTP worker thread count (default: 4)\n";
}

bool parse_args(int argc, char* argv[], ServerConfig& cfg) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next_value = [&](std::string& out) -> bool {
            if (i + 1 >= argc) {
                std::cerr << "Missing value for option: " << arg << '\n';
                return false;
            }
            out = argv[++i];
            return true;
        };

        std::string val;
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return false;
        } else if (arg == "--host") {
            if (!next_value(cfg.host)) return false;
        } else if (arg == "--port") {
            if (!next_value(val)) return false;
            const unsigned long parsed = std::stoul(val);
            if (parsed > 65535UL) {
                std::cerr << "Invalid port: " << val << '\n';
                return false;
            }
            cfg.port = static_cast<uint16_t>(parsed);
        } else if (arg == "--policy") {
            if (!next_value(cfg.policy)) return false;
        } else if (arg == "--capacity") {
            if (!next_value(val)) return false;
            cfg.capacity = static_cast<size_t>(std::stoull(val));
        } else if (arg == "--shards") {
            if (!next_value(val)) return false;
            cfg.shards = static_cast<size_t>(std::stoull(val));
        } else if (arg == "--threads") {
            if (!next_value(val)) return false;
            cfg.threads = static_cast<size_t>(std::stoull(val));
        } else {
            std::cerr << "Unknown option: " << arg << '\n';
            print_usage(argv[0]);
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char* argv[]) {
    ServerConfig cfg;
    try {
        if (!parse_args(argc, argv, cfg)) {
            return 1;
        }
    } catch (const std::exception& ex) {
        std::cerr << "Argument parse error: " << ex.what() << '\n';
        return 1;
    }

    kamacache::PolicyType policy;
    try {
        policy = kamacache::parse_policy(cfg.policy);
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << '\n';
        return 1;
    }

    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    kamacache::ShardedCache<std::string, std::string> cache(cfg.capacity, cfg.shards, policy);

    kamacache::HttpServer server(
        cfg.host,
        cfg.port,
        cfg.threads,
        1024,
        [&cache](const kamacache::HttpRequest& req) {
            return kamacache::dispatch_cache_request(req, cache);
        });

    if (!server.start()) {
        std::cerr << "Failed to start HTTP cache server.\n";
        return 1;
    }

    std::cout << "kama-cache-server listening on " << cfg.host << ':' << server.bound_port()
              << " (policy=" << kamacache::policy_to_string(policy)
              << ", capacity=" << cfg.capacity
              << ", shards=" << cache.shard_count()
              << ", threads=" << cfg.threads << ")" << std::endl;

    while (!g_shutdown_requested.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::cout << "Shutting down gracefully..." << std::endl;
    server.stop();
    return 0;
}
