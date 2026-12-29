#include "arc_cache.hpp"
#include "lfu_cache.hpp"
#include "lru_cache.hpp"
#include "sharded_cache.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

using kamacache::ArcCache;
using kamacache::ICachePolicy;
using kamacache::LfuCache;
using kamacache::LruCache;
using kamacache::PolicyType;
using kamacache::ShardedCache;

namespace {

template <typename CacheT>
void VerifyBasicContract() {
    CacheT cache(2);
    std::string val;

    EXPECT_EQ(cache.capacity(), 2u);
    EXPECT_EQ(cache.size(), 0u);
    EXPECT_FALSE(cache.get("missing", val));

    cache.put("a", "1");
    cache.put("b", "2");
    EXPECT_EQ(cache.size(), 2u);
    EXPECT_TRUE(cache.get("a", val));
    EXPECT_EQ(val, "1");

    // Overwrite existing key should not grow size.
    cache.put("a", "10");
    EXPECT_EQ(cache.size(), 2u);
    EXPECT_TRUE(cache.get("a", val));
    EXPECT_EQ(val, "10");

    // Remove existing & non-existing.
    EXPECT_TRUE(cache.remove("b"));
    EXPECT_FALSE(cache.remove("b"));
    EXPECT_EQ(cache.size(), 1u);

    cache.clear();
    EXPECT_EQ(cache.size(), 0u);
    EXPECT_EQ(cache.stats().hits, 0u);
    EXPECT_EQ(cache.stats().misses, 0u);
}

template <typename CacheT>
void VerifyZeroAndOneCapacity() {
    CacheT zero(0);
    std::string val;
    zero.put("k", "v");
    EXPECT_EQ(zero.size(), 0u);
    EXPECT_FALSE(zero.get("k", val));
    EXPECT_FALSE(zero.remove("k"));

    CacheT one(1);
    one.put("k1", "v1");
    EXPECT_EQ(one.size(), 1u);
    EXPECT_TRUE(one.get("k1", val));
    EXPECT_EQ(val, "v1");
    one.put("k2", "v2");
    EXPECT_EQ(one.size(), 1u);
    EXPECT_FALSE(one.get("k1", val));
    EXPECT_TRUE(one.get("k2", val));
    EXPECT_EQ(val, "v2");
}

template <typename CacheT>
void VerifyTtlExpiration() {
    CacheT cache(4);
    std::string val;
    cache.put("short", "temp", std::chrono::milliseconds{40});
    cache.put("long", "stay", std::chrono::milliseconds{5000});
    cache.put("forever", "perm", std::chrono::milliseconds{0});

    EXPECT_TRUE(cache.get("short", val));
    std::this_thread::sleep_for(std::chrono::milliseconds{60});

    // Lazy expiration on get.
    EXPECT_FALSE(cache.get("short", val));
    EXPECT_EQ(cache.stats().expirations, 1u);

    // Explicit purge on another expired key.
    cache.put("short2", "temp2", std::chrono::milliseconds{30});
    std::this_thread::sleep_for(std::chrono::milliseconds{50});
    EXPECT_EQ(cache.purge_expired(), 1u);
    EXPECT_TRUE(cache.get("long", val));
    EXPECT_TRUE(cache.get("forever", val));
}

} // namespace

TEST(CachePolicyTest, LruBasicAndBoundary) {
    VerifyBasicContract<LruCache<std::string, std::string>>();
    VerifyZeroAndOneCapacity<LruCache<std::string, std::string>>();
    VerifyTtlExpiration<LruCache<std::string, std::string>>();
}

TEST(CachePolicyTest, LfuBasicAndBoundary) {
    VerifyBasicContract<LfuCache<std::string, std::string>>();
    VerifyZeroAndOneCapacity<LfuCache<std::string, std::string>>();
    VerifyTtlExpiration<LfuCache<std::string, std::string>>();
}

TEST(CachePolicyTest, ArcBasicAndBoundary) {
    VerifyBasicContract<ArcCache<std::string, std::string>>();
    VerifyZeroAndOneCapacity<ArcCache<std::string, std::string>>();
    VerifyTtlExpiration<ArcCache<std::string, std::string>>();
}

TEST(LruEvictionTest, EvictsLeastRecentlyUsed) {
    LruCache<std::string, std::string> cache(2);
    std::string val;
    cache.put("a", "1");
    cache.put("b", "2");
    ASSERT_TRUE(cache.get("a", val)); // 'a' becomes MRU; 'b' is LRU
    cache.put("c", "3");              // evicts 'b'

    EXPECT_FALSE(cache.get("b", val));
    EXPECT_TRUE(cache.get("a", val));
    EXPECT_TRUE(cache.get("c", val));
    EXPECT_EQ(cache.stats().evictions, 1u);
}

TEST(LfuEvictionTest, EvictsLeastFrequentlyUsedWithLruTieBreak) {
    LfuCache<std::string, std::string> cache(2);
    std::string val;
    cache.put("a", "1"); // freq=1
    cache.put("b", "2"); // freq=1 (MRU)
    ASSERT_TRUE(cache.get("a", val)); // freq=2
    ASSERT_TRUE(cache.get("a", val)); // freq=3
    cache.put("c", "3"); // evicts 'b' (freq=1), not 'a'

    EXPECT_FALSE(cache.get("b", val));
    EXPECT_TRUE(cache.get("a", val));
    EXPECT_TRUE(cache.get("c", val));

    // Tie break: 'c' now has freq=2 (older than next? verify two freq=1 items).
    LfuCache<std::string, std::string> tie(2);
    tie.put("x", "1"); // freq=1, older
    tie.put("y", "2"); // freq=1, newer
    tie.put("z", "3"); // evicts 'x' (LRU within min_freq=1)
    EXPECT_FALSE(tie.get("x", val));
    EXPECT_TRUE(tie.get("y", val));
    EXPECT_TRUE(tie.get("z", val));
}

TEST(ArcEvictionTest, RetainsFrequentItemsDuringSequentialScan) {
    ArcCache<int, int> cache(4);
    int val = 0;

    // Warm two hot items into T2 by touching them more than once.
    cache.put(100, 100);
    cache.put(200, 200);
    ASSERT_TRUE(cache.get(100, val));
    ASSERT_TRUE(cache.get(200, val));
    ASSERT_TRUE(cache.get(100, val));
    ASSERT_TRUE(cache.get(200, val));

    // Inject sequential one-time scan noise.
    for (int i = 0; i < 6; ++i) {
        cache.put(i, i);
    }

    EXPECT_LE(cache.size(), 4u);
    EXPECT_TRUE(cache.get(100, val));
    EXPECT_TRUE(cache.get(200, val));
}

TEST(ShardedCacheTest, ConcurrentStressNoRace) {
    ShardedCache<std::string, std::string> cache(512, 8, PolicyType::ARC);
    std::atomic<uint64_t> ops_done{0};

    constexpr int kThreads = 6;
    constexpr int kOpsPerThread = 2000;
    std::vector<std::thread> threads;
    threads.reserve(kThreads);

    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([&, t]() {
            std::string val;
            for (int i = 0; i < kOpsPerThread; ++i) {
                const std::string key = "k_" + std::to_string((t * 31 + i) % 800);
                const int mod = i % 10;
                if (mod < 4) {
                    cache.put(key, "v_" + std::to_string(i),
                              (i % 20 == 0) ? std::chrono::milliseconds{20} : std::chrono::milliseconds{0});
                } else if (mod < 9) {
                    (void)cache.get(key, val);
                } else {
                    (void)cache.remove(key);
                }
                if (i % 500 == 0) {
                    (void)cache.purge_expired();
                    (void)cache.stats();
                }
                ops_done.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    for (auto& th : threads) {
        th.join();
    }

    EXPECT_EQ(ops_done.load(), static_cast<uint64_t>(kThreads * kOpsPerThread));
    EXPECT_LE(cache.stats().size, cache.total_capacity());
}
