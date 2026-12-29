#include "sharded_cache.hpp"

#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>
#include <thread>
#include <vector>

using kamacache::PolicyType;
using kamacache::ShardedCache;
using kamacache::make_policy;
using kamacache::policy_to_string;

namespace {

std::vector<int> generate_uniform_workload(size_t keyspace, size_t ops, uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> dist(0, static_cast<int>(keyspace - 1));
    std::vector<int> keys;
    keys.reserve(ops);
    for (size_t i = 0; i < ops; ++i) {
        keys.push_back(dist(rng));
    }
    return keys;
}

std::vector<int> generate_zipf_workload(size_t keyspace, size_t ops, double alpha, uint32_t seed) {
    std::vector<double> weights;
    weights.reserve(keyspace);
    for (size_t i = 1; i <= keyspace; ++i) {
        weights.push_back(1.0 / std::pow(static_cast<double>(i), alpha));
    }
    std::discrete_distribution<int> dist(weights.begin(), weights.end());
    std::mt19937 rng(seed);
    std::vector<int> keys;
    keys.reserve(ops);
    for (size_t i = 0; i < ops; ++i) {
        keys.push_back(dist(rng));
    }
    return keys;
}

std::vector<int> generate_scan_pollution_workload(size_t hot_keys, size_t ops, uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> coin(0, 99);
    std::uniform_int_distribution<int> hot_dist(0, static_cast<int>(hot_keys - 1));
    std::vector<int> keys;
    keys.reserve(ops);
    int scan_cursor = static_cast<int>(hot_keys) + 1000;
    for (size_t i = 0; i < ops; ++i) {
        if (coin(rng) < 75) {
            keys.push_back(hot_dist(rng));
        } else {
            keys.push_back(scan_cursor++);
        }
    }
    return keys;
}

double run_hit_rate(PolicyType policy, size_t capacity, const std::vector<int>& keys) {
    auto cache = make_policy<int, int>(policy, capacity);
    int out = 0;
    for (int key : keys) {
        if (!cache->get(key, out)) {
            cache->put(key, key);
        }
    }
    return cache->stats().hit_rate() * 100.0;
}

double run_shard_throughput(size_t capacity, size_t shards, size_t threads, size_t ops_per_thread) {
    ShardedCache<int, int> cache(capacity, shards, PolicyType::LRU);
    // Warm up half the capacity.
    for (size_t k = 0; k < capacity / 2; ++k) {
        cache.put(static_cast<int>(k), static_cast<int>(k));
    }

    std::vector<std::thread> workers;
    workers.reserve(threads);

    const auto start = std::chrono::steady_clock::now();
    for (size_t t = 0; t < threads; ++t) {
        workers.emplace_back([&, t]() {
            std::mt19937 rng(static_cast<uint32_t>(1000 + t));
            std::uniform_int_distribution<int> key_dist(0, static_cast<int>(capacity - 1));
            std::uniform_int_distribution<int> op_dist(0, 9);
            int val = 0;
            for (size_t i = 0; i < ops_per_thread; ++i) {
                const int k = key_dist(rng);
                if (op_dist(rng) < 8) {
                    (void)cache.get(k, val);
                } else {
                    cache.put(k, k);
                }
            }
        });
    }
    for (auto& w : workers) {
        w.join();
    }
    const auto end = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(end - start).count();
    const double total_ops = static_cast<double>(threads * ops_per_thread);
    return (seconds > 0.0) ? (total_ops / seconds) : 0.0;
}

} // namespace

int main() {
    constexpr size_t kCapacity = 200;
    constexpr size_t kOps = 100000;

    const auto uniform = generate_uniform_workload(1000, kOps, 42);
    const auto zipf = generate_zipf_workload(1000, kOps, 1.1, 42);
    const auto scan = generate_scan_pollution_workload(150, kOps, 42);

    std::cout << "## Policy Hit Rate (capacity=" << kCapacity << ", ops=" << kOps << ")\n\n";
    std::cout << "| Policy | Uniform (%) | Zipf alpha=1.1 (%) | Hot-Set + Scan (%) |\n";
    std::cout << "| :--- | :---: | :---: | :---: |\n";
    std::cout << std::fixed << std::setprecision(2);
    for (PolicyType p : {PolicyType::LRU, PolicyType::LFU, PolicyType::ARC}) {
        std::cout << "| " << policy_to_string(p)
                  << " | " << run_hit_rate(p, kCapacity, uniform)
                  << " | " << run_hit_rate(p, kCapacity, zipf)
                  << " | " << run_hit_rate(p, kCapacity, scan) << " |\n";
    }

    constexpr size_t kBenchCap = 4096;
    constexpr size_t kThreads = 4;
    constexpr size_t kOpsPerThread = 200000;

    std::cout << "\n## Sharded LRU Throughput (capacity=" << kBenchCap
              << ", threads=" << kThreads
              << ", 80% GET / 20% PUT)\n\n";
    std::cout << "| Shards | Throughput (ops/sec) |\n";
    std::cout << "| :---: | :---: |\n";
    std::cout << std::fixed << std::setprecision(0);
    for (size_t s : {1u, 4u, 8u, 16u}) {
        std::cout << "| " << s << " | " << run_shard_throughput(kBenchCap, s, kThreads, kOpsPerThread) << " |\n";
    }
    return 0;
}
