#pragma once

#include "cache_policy.hpp"

#include <limits>
#include <list>
#include <unordered_map>
#include <vector>

namespace kamacache {

// O(1) Least Frequently Used (LFU) cache with LRU tie-breaking and optional TTL.
// Not internally synchronized; wrap in ShardedCache for concurrent access.
template <typename Key, typename Value>
class LfuCache final : public ICachePolicy<Key, Value> {
public:
    explicit LfuCache(size_t capacity) : capacity_(capacity) {}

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
            promote_node(it->second);
            return;
        }

        if (index_.size() >= capacity_) {
            evict_one();
        }

        auto& list_one = freq_lists_[1];
        list_one.push_front(Node{key, value, 1, has_ttl, expire_at});
        index_.emplace(key, list_one.begin());
        min_freq_ = 1;
    }

    bool get(const Key& key, Value& out_value) override {
        auto it = index_.find(key);
        if (it == index_.end()) {
            ++misses_;
            return false;
        }

        if (is_expired(*it->second, Clock::now())) {
            erase_by_iterator(it);
            ++expirations_;
            ++misses_;
            return false;
        }

        out_value = it->second->value;
        promote_node(it->second);
        ++hits_;
        return true;
    }

    bool remove(const Key& key) override {
        auto it = index_.find(key);
        if (it == index_.end()) {
            return false;
        }
        erase_by_iterator(it);
        ++removes_;
        return true;
    }

    size_t size() const override { return index_.size(); }

    size_t capacity() const override { return capacity_; }

    void clear() override {
        freq_lists_.clear();
        index_.clear();
        min_freq_ = 0;
        hits_ = 0;
        misses_ = 0;
        puts_ = 0;
        evictions_ = 0;
        expirations_ = 0;
        removes_ = 0;
    }

    size_t purge_expired() override {
        const auto now = Clock::now();
        std::vector<Key> expired_keys;
        for (const auto& kv : index_) {
            if (is_expired(*kv.second, now)) {
                expired_keys.push_back(kv.first);
            }
        }
        for (const auto& key : expired_keys) {
            auto it = index_.find(key);
            if (it != index_.end()) {
                erase_by_iterator(it);
                ++expirations_;
            }
        }
        return expired_keys.size();
    }

    CacheStats stats() const override {
        return CacheStats{hits_, misses_, puts_, evictions_, expirations_, removes_, index_.size(), capacity_};
    }

private:
    struct Node {
        Key key;
        Value value;
        size_t freq = 1;
        bool has_ttl = false;
        Clock::time_point expire_at{};
    };

    using NodeList = std::list<Node>;
    using IndexMap = std::unordered_map<Key, typename NodeList::iterator>;

    static bool is_expired(const Node& node, Clock::time_point now) {
        return node.has_ttl && now >= node.expire_at;
    }

    void promote_node(typename NodeList::iterator node_it) {
        const size_t old_freq = node_it->freq;
        const size_t new_freq = old_freq + 1;

        // Access/create destination bucket first so any unordered_map rehash
        // completes before we look up old_freq and splice.
        auto& new_list = freq_lists_[new_freq];
        auto old_it = freq_lists_.find(old_freq);
        node_it->freq = new_freq;
        new_list.splice(new_list.begin(), old_it->second, node_it);

        if (old_it->second.empty()) {
            freq_lists_.erase(old_it);
            if (min_freq_ == old_freq) {
                min_freq_ = new_freq;
            }
        }
    }

    void evict_one() {
        auto bucket_it = freq_lists_.find(min_freq_);
        if (bucket_it == freq_lists_.end() || bucket_it->second.empty()) {
            recompute_min_freq();
            bucket_it = freq_lists_.find(min_freq_);
            if (bucket_it == freq_lists_.end() || bucket_it->second.empty()) {
                return;
            }
        }

        const Key& victim_key = bucket_it->second.back().key;
        index_.erase(victim_key);
        bucket_it->second.pop_back();
        if (bucket_it->second.empty()) {
            freq_lists_.erase(bucket_it);
            recompute_min_freq();
        }
        ++evictions_;
    }

    void erase_by_iterator(typename IndexMap::iterator idx_it) {
        auto node_it = idx_it->second;
        const size_t freq = node_it->freq;
        index_.erase(idx_it);

        auto bucket_it = freq_lists_.find(freq);
        if (bucket_it != freq_lists_.end()) {
            bucket_it->second.erase(node_it);
            if (bucket_it->second.empty()) {
                freq_lists_.erase(bucket_it);
                if (min_freq_ == freq) {
                    recompute_min_freq();
                }
            }
        }
    }

    void recompute_min_freq() {
        if (freq_lists_.empty()) {
            min_freq_ = 0;
            return;
        }
        size_t best = std::numeric_limits<size_t>::max();
        for (const auto& kv : freq_lists_) {
            if (!kv.second.empty() && kv.first < best) {
                best = kv.first;
            }
        }
        min_freq_ = (best == std::numeric_limits<size_t>::max()) ? 0 : best;
    }

    size_t capacity_;
    size_t min_freq_ = 0;
    std::unordered_map<size_t, NodeList> freq_lists_;
    IndexMap index_;

    mutable uint64_t hits_ = 0;
    mutable uint64_t misses_ = 0;
    uint64_t puts_ = 0;
    uint64_t evictions_ = 0;
    mutable uint64_t expirations_ = 0;
    uint64_t removes_ = 0;
};

} // namespace kamacache
