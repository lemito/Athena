#include <library/cpp/snowflake_id_generator/gen.hpp>

#include <userver/utest/utest.hpp>

#include <cctype>
#include <cstdint>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using Snowflake = SnowflakeIdGenerator<>;

UTEST(SnowflakeIdGenerator, GeneratesUniqueIds) {
    Snowflake gen(0);

    std::set<uint64_t> ids;
    for (int i = 0; i < 1000; ++i) {
        EXPECT_TRUE(ids.insert(gen.NextId()).second);
    }
}

UTEST(SnowflakeIdGenerator, IdsAreStrictlyMonotonic) {
    Snowflake gen(0);

    uint64_t prev = gen.NextId();
    for (int i = 0; i < 1000; ++i) {
        const uint64_t id = gen.NextId();
        EXPECT_GT(id, prev);
        prev = id;
    }
}

UTEST(SnowflakeIdGenerator, NextIdStringIsFixedWidthHex) {
    Snowflake gen(0);

    const std::string id_str = gen.NextIdString();
    ASSERT_EQ(id_str.size(), 16u);
    for (char c : id_str) {
        EXPECT_TRUE(std::isxdigit(static_cast<unsigned char>(c)));
    }
}

UTEST(SnowflakeIdGenerator, RejectsNodeIdAboveMax) {
    EXPECT_THROW(Snowflake(1ULL << 10), std::runtime_error);
}

UTEST_MT(SnowflakeIdGenerator, ThreadSafeWithMutex, 4) {
    SnowflakeIdGenerator<1767225600000ULL, std::mutex> gen(0);

    constexpr int kIdsPerThread = 500;
    std::vector<std::vector<uint64_t>> per_thread(4);
    std::vector<std::thread> threads;
    for (std::size_t i = 0; i < per_thread.size(); ++i) {
        threads.emplace_back([i, &gen, &per_thread] {
            per_thread[i].reserve(kIdsPerThread);
            for (int j = 0; j < kIdsPerThread; ++j) {
                per_thread[i].push_back(gen.NextId());
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }

    std::set<uint64_t> ids;
    for (const auto& part : per_thread) {
        for (uint64_t id : part) {
            EXPECT_TRUE(ids.insert(id).second);
        }
    }
}

}  // namespace
