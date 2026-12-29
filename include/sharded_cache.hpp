#pragma once

#include "arc_cache.hpp"
#include "cache_policy.hpp"
#include "lfu_cache.hpp"
#include "lru_cache.hpp"

#include <algorithm>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace kamacache {

enum class PolicyType {
    LRU,
    LFU,
    ARC,
};

inline std::string policy_to_string(PolicyType policy) {
    switch (policy) {
        case PolicyType::LRU:
            return "lru";
        case PolicyType::LFU:
            return "lfu";
        case PolicyType::ARC:
            return "arc";
    }
    return "unknown";
}

inline PolicyType parse_policy(std::string_view name) {
    if (name == "lru" || name == "LRU") {
        return PolicyType::LRU;
    }
    if (name == "lfu" || name == "LFU") {
        return PolicyType::LFU;
    }
    if (name == "arc" || name == "ARC") {
        return PolicyType::ARC;
    }
    throw std::invalid_argument("Unsupported cache policy: " + std::string(name));
}

template <typename Key, typename Value>
std::unique_ptr<ICachePolicy<Key, Value>> make_policy(PolicyType policy, size_t capacity) {
    switch (policy) {
        case PolicyType::LRU:
            return std::make_unique<LruCache<Key, Value>>(capacity);
        case PolicyType::LFU:
            return std::make_unique<LfuCache<Key, Value>>(capacity);
        case PolicyType::ARC:
            return std::make_unique<ArcCache<Key, Value>>(capacity);
    }
    throw std::invalid_argument("Unknown policy enum value");
}

// Thread-safe sharded cache that partitions keys across N independent mutex-guarded shards.
template <typename Key, typename Value>
class ShardedCache {
public:
    ShardedCache(size_t total_capacity, size_t requested_shards, PolicyType policy)
        : total_capacity_(total_capacity), policy_(policy) {
        const size_t safe_requested = std::max<size_t>(1, requested_shards);
        const size_t shard_count = (total_capacity == 0)
            ? 1
            : std::max<size_t>(1, std::min(safe_requested, total_capacity));

        const size_t base = total_capacity / shard_count;
        const size_t rem = total_capacity % shard_count;

        shards_.reserve(shard_count);
        for (size_t i = 0; i < shard_count; ++i) {
            const size_t cap = base + (i < rem ? 1 : 0);
            auto shard = std::make_unique<Shard>();
            shard->policy = make_policy<Key, Value>(policy, cap);
            shards_.push_back(std::move(shard));
        }
    }

    void put(const Key& key,
             const Value& value,
             std::chrono::milliseconds ttl = std::chrono::milliseconds{0}) {
        Shard& shard = shard_for(key);
        std::lock_guard<std::mutex> lock(shard.mutex);
        shard.policy->put(key, value, ttl);
    }

    bool get(const Key& key, Value& out_value) {
        Shard& shard = shard_for(key);
        std::lock_guard<std::mutex> lock(shard.mutex);
        return shard.policy->get(key, out_value);
    }

    bool remove(const Key& key) {
        Shard& shard = shard_for(key);
        std::lock_guard<std::mutex> lock(shard.mutex);
        return shard.policy->remove(key);
    }

    size_t purge_expired() {
        size_t total = 0;
        for (const auto& shard : shards_) {
            std::lock_guard<std::mutex> lock(shard->mutex);
            total += shard->policy->purge_expired();
        }
        return total;
    }

    void clear() {
        for (const auto& shard : shards_) {
            std::lock_guard<std::mutex> lock(shard->mutex);
            shard->policy->clear();
        }
    }

    CacheStats stats() const {
        CacheStats total;
        for (const auto& shard : shards_) {
            std::lock_guard<std::mutex> lock(shard->mutex);
            total += shard->policy->stats();
        }
        return total;
    }

    size_t shard_count() const { return shards_.size(); }
    size_t total_capacity() const { return total_capacity_; }
    PolicyType policy() const { return policy_; }

private:
    struct Shard {
        mutable std::mutex mutex;
        std::unique_ptr<ICachePolicy<Key, Value>> policy;
    };

    Shard& shard_for(const Key& key) const {
        const size_t idx = std::hash<Key>{}(key) % shards_.size();
        return *shards_[idx];
    }

    size_t total_capacity_;
    PolicyType policy_;
    std::vector<std::unique_ptr<Shard>> shards_;
};

} // namespace kamacache
