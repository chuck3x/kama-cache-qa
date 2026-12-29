#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace kamacache {

using Clock = std::chrono::steady_clock;

struct CacheStats {
    uint64_t hits = 0;
    uint64_t misses = 0;
    uint64_t puts = 0;
    uint64_t evictions = 0;
    uint64_t expirations = 0;
    uint64_t removes = 0;
    size_t size = 0;
    size_t capacity = 0;

    double hit_rate() const {
        const uint64_t total = hits + misses;
        if (total == 0) {
            return 0.0;
        }
        return static_cast<double>(hits) / static_cast<double>(total);
    }

    CacheStats& operator+=(const CacheStats& other) {
        hits += other.hits;
        misses += other.misses;
        puts += other.puts;
        evictions += other.evictions;
        expirations += other.expirations;
        removes += other.removes;
        size += other.size;
        capacity += other.capacity;
        return *this;
    }
};

template <typename Key, typename Value>
class ICachePolicy {
public:
    virtual ~ICachePolicy() = default;

    // ttl <= 0 means no expiration.
    virtual void put(const Key& key,
                     const Value& value,
                     std::chrono::milliseconds ttl = std::chrono::milliseconds{0}) = 0;

    virtual bool get(const Key& key, Value& out_value) = 0;

    virtual bool remove(const Key& key) = 0;

    virtual size_t size() const = 0;

    virtual size_t capacity() const = 0;

    virtual void clear() = 0;

    virtual size_t purge_expired() = 0;

    virtual CacheStats stats() const = 0;
};

} // namespace kamacache
