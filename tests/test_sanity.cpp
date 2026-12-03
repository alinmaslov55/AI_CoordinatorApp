#include <gtest/gtest.h>
#include <asio.hpp>
#include <nlohmann/json.hpp>

#include <atomic>
#include <concepts>
#include <ranges>
#include <thread>
#include <vector>

namespace {

template <typename T>
concept Numeric = std::integral<T> || std::floating_point<T>;

template <Numeric T>
T double_value(T v) {
    return v * static_cast<T>(2);
}

} // namespace

TEST(SanityCheck, Cpp20RangesAndConceptsWork) {
    const std::vector<int> values{1, 2, 3, 4, 5};
    auto even_doubled = values
        | std::views::filter([](int x) { return x % 2 == 0; })
        | std::views::transform([](int x) { return double_value(x); });

    std::vector<int> result(even_doubled.begin(), even_doubled.end());
    ASSERT_EQ(result.size(), 2U);
    EXPECT_EQ(result[0], 4);
    EXPECT_EQ(result[1], 8);
}

TEST(SanityCheck, JThreadWorks) {
    std::atomic<int> counter{0};
    {
        std::jthread worker([&counter]() { counter.fetch_add(1); });
    }
    EXPECT_EQ(counter.load(), 1);
}

TEST(SanityCheck, StandaloneAsioAndJsonWork) {
    asio::io_context io;
    bool executed = false;
    asio::post(io, [&executed]() { executed = true; });
    io.run();
    EXPECT_TRUE(executed);

    const nlohmann::json j = {{"status", "OK"}, {"nodes", 3}};
    EXPECT_EQ(j.at("status").get<std::string>(), "OK");
    EXPECT_EQ(j.at("nodes").get<int>(), 3);
}