#pragma once

#include "cache_policy.hpp"

#include <list>
#include <unordered_map>

namespace kamacache {

// O(1) Least Recently Used (LRU) cache with optional per-key TTL.
// Not internally synchronized; wrap in ShardedCache for concurrent access.
template <typename Key, typename Value>
class LruCache final : public ICachePolicy<Key, Value> {
public:
    explicit LruCache(size_t capacity) : capacity_(capacity) {}

    void put(const Key& key,
             const Value& value,
             std::chrono::milliseconds ttl = std::chrono::milliseconds{0}) override {
        if (capacity_ == 0) {
            return;
        }
        ++puts_;

        const bool has_ttl = ttl.count() > 0;
        const auto expire_at = has_ttl ? (Clock::now() + ttl) : Clock::time_point{};

        auto it = index_.find(key);
        if (it != index_.end()) {
            it->second->value = value;
            it->second->has_ttl = has_ttl;
            it->second->expire_at = expire_at;
            items_.splice(items_.begin(), items_, it->second);
            return;
        }

        if (items_.size() >= capacity_) {
            const Key& evicted_key = items_.back().key;
            index_.erase(evicted_key);
            items_.pop_back();
            ++evictions_;
        }

        items_.push_front(Node{key, value, has_ttl, expire_at});
        index_.emplace(key, items_.begin());
    }

    bool get(const Key& key, Value& out_value) override {
        auto it = index_.find(key);
        if (it == index_.end()) {
            ++misses_;
            return false;
        }

        if (is_expired(*it->second, Clock::now())) {
            items_.erase(it->second);
            index_.erase(it);
            ++expirations_;
            ++misses_;
            return false;
        }

        items_.splice(items_.begin(), items_, it->second);
        out_value = it->second->value;
        ++hits_;
        return true;
    }

    bool remove(const Key& key) override {
        auto it = index_.find(key);
        if (it == index_.end()) {
            return false;
        }
        items_.erase(it->second);
        index_.erase(it);
        ++removes_;
        return true;
    }

    size_t size() const override { return items_.size(); }

    size_t capacity() const override { return capacity_; }

    void clear() override {
        items_.clear();
        index_.clear();
        hits_ = 0;
        misses_ = 0;
        puts_ = 0;
        evictions_ = 0;
        expirations_ = 0;
        removes_ = 0;
    }

    size_t purge_expired() override {
        const auto now = Clock::now();
        size_t removed = 0;
        for (auto it = items_.begin(); it != items_.end();) {
            if (is_expired(*it, now)) {
                index_.erase(it->key);
                it = items_.erase(it);
                ++expirations_;
                ++removed;
            } else {
                ++it;
            }
        }
        return removed;
    }

    CacheStats stats() const override {
        return CacheStats{hits_, misses_, puts_, evictions_, expirations_, removes_, items_.size(), capacity_};
    }

private:
    struct Node {
        Key key;
        Value value;
        bool has_ttl = false;
        Clock::time_point expire_at{};
    };

    static bool is_expired(const Node& node, Clock::time_point now) {
        return node.has_ttl && now >= node.expire_at;
    }

    size_t capacity_;
    std::list<Node> items_; // front = MRU, back = LRU
    std::unordered_map<Key, typename std::list<Node>::iterator> index_;

    mutable uint64_t hits_ = 0;
    mutable uint64_t misses_ = 0;
    uint64_t puts_ = 0;
    uint64_t evictions_ = 0;
    mutable uint64_t expirations_ = 0;
    uint64_t removes_ = 0;
};

} // namespace kamacache
