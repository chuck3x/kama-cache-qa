#pragma once

#include "cache_policy.hpp"

#include <algorithm>
#include <list>
#include <unordered_map>

namespace kamacache {

// Adaptive Replacement Cache (ARC) balancing recency (T1) and frequency (T2)
// with ghost lists (B1, B2) and optional per-key TTL.
// Not internally synchronized; wrap in ShardedCache for concurrent access.
template <typename Key, typename Value>
class ArcCache final : public ICachePolicy<Key, Value> {
public:
    explicit ArcCache(size_t capacity) : capacity_(capacity) {}

    void put(const Key& key,
             const Value& value,
             std::chrono::milliseconds ttl = std::chrono::milliseconds{0}) override {
        if (capacity_ == 0) {
            return;
        }
        ++puts_;

        const bool has_ttl = ttl.count() > 0;
        const auto expire_at = has_ttl ? (Clock::now() + ttl) : Clock::time_point{};

        // Case 1: already in T1 -> update and promote to T2 MRU.
        if (auto it1 = t1_map_.find(key); it1 != t1_map_.end()) {
            auto node_it = it1->second;
            node_it->value = value;
            node_it->has_ttl = has_ttl;
            node_it->expire_at = expire_at;
            t1_map_.erase(it1);
            t2_.splice(t2_.begin(), t1_, node_it);
            t2_map_.emplace(key, node_it);
            return;
        }

        // Case 2: already in T2 -> update and move to T2 MRU.
        if (auto it2 = t2_map_.find(key); it2 != t2_map_.end()) {
            auto node_it = it2->second;
            node_it->value = value;
            node_it->has_ttl = has_ttl;
            node_it->expire_at = expire_at;
            t2_.splice(t2_.begin(), t2_, node_it);
            return;
        }

        // Case 3: ghost hit in B1 -> favor recency by increasing p_.
        if (auto gb1 = b1_map_.find(key); gb1 != b1_map_.end()) {
            const size_t delta = (b1_.size() >= b2_.size()) ? 1 : (b2_.size() / b1_.size());
            p_ = std::min(capacity_, p_ + delta);
            replace(false);
            b1_.erase(gb1->second);
            b1_map_.erase(gb1);
            insert_t2_front(key, value, has_ttl, expire_at);
            return;
        }

        // Case 4: ghost hit in B2 -> favor frequency by decreasing p_.
        if (auto gb2 = b2_map_.find(key); gb2 != b2_map_.end()) {
            const size_t delta = (b2_.size() >= b1_.size()) ? 1 : (b1_.size() / b2_.size());
            p_ = (p_ > delta) ? (p_ - delta) : 0;
            replace(true);
            b2_.erase(gb2->second);
            b2_map_.erase(gb2);
            insert_t2_front(key, value, has_ttl, expire_at);
            return;
        }

        // Case 5: completely unseen key.
        const size_t l1_len = t1_.size() + b1_.size();
        if (l1_len == capacity_) {
            if (t1_.size() < capacity_ && !b1_.empty()) {
                b1_map_.erase(b1_.back());
                b1_.pop_back();
                replace(false);
            } else if (!t1_.empty()) {
                t1_map_.erase(t1_.back().key);
                t1_.pop_back();
                ++evictions_;
            }
        } else if (l1_len < capacity_) {
            const size_t total = l1_len + t2_.size() + b2_.size();
            if (total >= capacity_) {
                if (total >= 2 * capacity_ && !b2_.empty()) {
                    b2_map_.erase(b2_.back());
                    b2_.pop_back();
                }
                replace(false);
            }
        }

        // Defensive invariant check after TTL expirations.
        while (t1_.size() + t2_.size() >= capacity_) {
            replace(false);
        }

        t1_.push_front(Entry{key, value, has_ttl, expire_at});
        t1_map_.emplace(key, t1_.begin());
    }

    bool get(const Key& key, Value& out_value) override {
        const auto now = Clock::now();

        if (auto it1 = t1_map_.find(key); it1 != t1_map_.end()) {
            auto node_it = it1->second;
            if (is_expired(*node_it, now)) {
                t1_.erase(node_it);
                t1_map_.erase(it1);
                ++expirations_;
                ++misses_;
                return false;
            }
            out_value = node_it->value;
            t1_map_.erase(it1);
            t2_.splice(t2_.begin(), t1_, node_it);
            t2_map_.emplace(key, node_it);
            ++hits_;
            return true;
        }

        if (auto it2 = t2_map_.find(key); it2 != t2_map_.end()) {
            auto node_it = it2->second;
            if (is_expired(*node_it, now)) {
                t2_.erase(node_it);
                t2_map_.erase(it2);
                ++expirations_;
                ++misses_;
                return false;
            }
            out_value = node_it->value;
            t2_.splice(t2_.begin(), t2_, node_it);
            ++hits_;
            return true;
        }

        ++misses_;
        return false;
    }

    bool remove(const Key& key) override {
        if (auto it1 = t1_map_.find(key); it1 != t1_map_.end()) {
            t1_.erase(it1->second);
            t1_map_.erase(it1);
            ++removes_;
            return true;
        }
        if (auto it2 = t2_map_.find(key); it2 != t2_map_.end()) {
            t2_.erase(it2->second);
            t2_map_.erase(it2);
            ++removes_;
            return true;
        }
        return false;
    }

    size_t size() const override { return t1_.size() + t2_.size(); }

    size_t capacity() const override { return capacity_; }

    void clear() override {
        t1_.clear();
        t2_.clear();
        b1_.clear();
        b2_.clear();
        t1_map_.clear();
        t2_map_.clear();
        b1_map_.clear();
        b2_map_.clear();
        p_ = 0;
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
        for (auto it = t1_.begin(); it != t1_.end();) {
            if (is_expired(*it, now)) {
                t1_map_.erase(it->key);
                it = t1_.erase(it);
                ++expirations_;
                ++removed;
            } else {
                ++it;
            }
        }
        for (auto it = t2_.begin(); it != t2_.end();) {
            if (is_expired(*it, now)) {
                t2_map_.erase(it->key);
                it = t2_.erase(it);
                ++expirations_;
                ++removed;
            } else {
                ++it;
            }
        }
        return removed;
    }

    CacheStats stats() const override {
        return CacheStats{hits_, misses_, puts_, evictions_, expirations_, removes_, size(), capacity_};
    }

private:
    struct Entry {
        Key key;
        Value value;
        bool has_ttl = false;
        Clock::time_point expire_at{};
    };

    static bool is_expired(const Entry& entry, Clock::time_point now) {
        return entry.has_ttl && now >= entry.expire_at;
    }

    void trim_ghost(std::list<Key>& ghost_list,
                    std::unordered_map<Key, typename std::list<Key>::iterator>& ghost_map) {
        while (ghost_list.size() > capacity_) {
            ghost_map.erase(ghost_list.back());
            ghost_list.pop_back();
        }
    }

    void push_ghost(std::list<Key>& ghost_list,
                    std::unordered_map<Key, typename std::list<Key>::iterator>& ghost_map,
                    const Key& key) {
        if (auto it = ghost_map.find(key); it != ghost_map.end()) {
            ghost_list.splice(ghost_list.begin(), ghost_list, it->second);
            return;
        }
        ghost_list.push_front(key);
        ghost_map.emplace(key, ghost_list.begin());
        trim_ghost(ghost_list, ghost_map);
    }

    void replace(bool key_in_b2) {
        if (!t1_.empty() && (t1_.size() > p_ || (key_in_b2 && t1_.size() == p_))) {
            const Key victim_key = t1_.back().key;
            t1_map_.erase(victim_key);
            t1_.pop_back();
            push_ghost(b1_, b1_map_, victim_key);
            ++evictions_;
        } else if (!t2_.empty()) {
            const Key victim_key = t2_.back().key;
            t2_map_.erase(victim_key);
            t2_.pop_back();
            push_ghost(b2_, b2_map_, victim_key);
            ++evictions_;
        }
    }

    void insert_t2_front(const Key& key, const Value& value, bool has_ttl, Clock::time_point expire_at) {
        while (t1_.size() + t2_.size() >= capacity_) {
            replace(false);
        }
        t2_.push_front(Entry{key, value, has_ttl, expire_at});
        t2_map_.emplace(key, t2_.begin());
    }

    size_t capacity_;
    size_t p_ = 0;

    std::list<Entry> t1_;
    std::list<Entry> t2_;
    std::list<Key> b1_;
    std::list<Key> b2_;

    std::unordered_map<Key, typename std::list<Entry>::iterator> t1_map_;
    std::unordered_map<Key, typename std::list<Entry>::iterator> t2_map_;
    std::unordered_map<Key, typename std::list<Key>::iterator> b1_map_;
    std::unordered_map<Key, typename std::list<Key>::iterator> b2_map_;

    mutable uint64_t hits_ = 0;
    mutable uint64_t misses_ = 0;
    uint64_t puts_ = 0;
    uint64_t evictions_ = 0;
    mutable uint64_t expirations_ = 0;
    uint64_t removes_ = 0;
};

} // namespace kamacache
