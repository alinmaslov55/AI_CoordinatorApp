#include <gtest/gtest.h>

#include "concurrency/async_fanout.hpp"
#include "concurrency/thread_pool.hpp"
#include "concurrency/thread_safe_queue.hpp"

#include <atomic>
#include <chrono>
#include <latch>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using namespace ai_coord::concurrency;

TEST(ThreadSafeQueueTest, EnforcesBackpressureAndFifoOrdering) {
    ThreadSafeQueue<int> queue(2U);

    EXPECT_TRUE(queue.try_push(10));
    EXPECT_TRUE(queue.try_push(20));
    // Coada este plină -> backpressure
    EXPECT_FALSE(queue.try_push(30));
    EXPECT_EQ(queue.size(), 2U);

    EXPECT_EQ(queue.pop(), 10);
    EXPECT_TRUE(queue.try_push(30));
    EXPECT_EQ(queue.pop(), 20);
    EXPECT_EQ(queue.pop(), 30);
    EXPECT_EQ(queue.size(), 0U);
}

TEST(ThreadSafeQueueTest, ShutdownDrainsRemainingItemsThenWakesConsumers) {
    ThreadSafeQueue<int> queue(4U);
    ASSERT_TRUE(queue.try_push(1));
    ASSERT_TRUE(queue.try_push(2));

    queue.shutdown(false);
    EXPECT_FALSE(queue.try_push(3));

    EXPECT_EQ(queue.pop(), 1);
    EXPECT_EQ(queue.pop(), 2);
    EXPECT_EQ(queue.pop(), std::nullopt);
}

TEST(ThreadSafeQueueTest, MultiProducerMultiConsumerStress) {
    constexpr int kProducers = 4;
    constexpr int kConsumers = 4;
    constexpr int kItemsPerProducer = 500;

    ThreadSafeQueue<int> queue(32U);
    std::atomic<long long> consumed_sum{0};
    std::atomic<int> consumed_count{0};

    std::vector<std::jthread> consumers;
    consumers.reserve(kConsumers);
    for (int c = 0; c < kConsumers; ++c) {
        consumers.emplace_back([&]() {
            while (auto val = queue.pop()) {
                consumed_sum.fetch_add(*val, std::memory_order_relaxed);
                consumed_count.fetch_add(1, std::memory_order_relaxed);
            }
        });
    }

    {
        std::vector<std::jthread> producers;
        producers.reserve(kProducers);
        for (int p = 0; p < kProducers; ++p) {
            producers.emplace_back([&, p]() {
                for (int i = 1; i <= kItemsPerProducer; ++i) {
                    EXPECT_TRUE(queue.push(p * kItemsPerProducer + i));
                }
            });
        }
    } // Toți producătorii s-au terminat

    queue.shutdown(false);
    consumers.clear(); // Join toți consumatorii

    const int total_items = kProducers * kItemsPerProducer;
    const long long expected_sum =
        static_cast<long long>(total_items) * (total_items + 1LL) / 2LL;

    EXPECT_EQ(consumed_count.load(), total_items);
    EXPECT_EQ(consumed_sum.load(), expected_sum);
}

TEST(ThreadPoolTest, ExecutesTasksConcurrentlyAndPropagatesExceptions) {
    ThreadPool pool(4U, 64U);

    // Dovadă deterministă de execuție paralelă reală pe 3 fire simultan (fără timing flakiness)
    std::latch all_started(3);
    std::vector<std::future<int>> futures;
    for (int i = 1; i <= 3; ++i) {
        futures.push_back(pool.submit([&all_started, i]() {
            all_started.arrive_and_wait();
            return i * 10;
        }));
    }

    const auto results = when_all(futures);
    ASSERT_EQ(results.size(), 3U);
    EXPECT_EQ(results[0], 10);
    EXPECT_EQ(results[1], 20);
    EXPECT_EQ(results[2], 30);

    // Verificare propagare excepție prin std::future
    auto failing_future = pool.submit([]() -> int {
        throw std::runtime_error("boom inside worker");
    });
    EXPECT_THROW((void)failing_future.get(), std::runtime_error);
}

TEST(ThreadPoolTest, TrySubmitAppliesBackpressureWhenQueueIsFull) {
    // 1 worker blocat + coadă de capacitate 2
    ThreadPool pool(1U, 2U);

    std::promise<void> release_worker;
    auto release_shared = release_worker.get_future().share();
    std::latch worker_busy(1);

    auto f_blocking = pool.try_submit([&]() {
        worker_busy.count_down();
        release_shared.wait();
        return 1;
    });
    ASSERT_TRUE(f_blocking.has_value());
    worker_busy.wait(); // Acum singurul worker e ocupat

    auto f_q1 = pool.try_submit([]() { return 2; });
    auto f_q2 = pool.try_submit([]() { return 3; });
    auto f_rejected = pool.try_submit([]() { return 4; });

    EXPECT_TRUE(f_q1.has_value());
    EXPECT_TRUE(f_q2.has_value());
    EXPECT_FALSE(f_rejected.has_value());

    release_worker.set_value();

    EXPECT_EQ(f_blocking->get(), 1);
    EXPECT_EQ(f_q1->get(), 2);
    EXPECT_EQ(f_q2->get(), 3);
}

TEST(ThreadPoolTest, GracefulShutdownDrainsQueuedTasksAndRejectsNewOnes) {
    std::atomic<int> executed{0};
    {
        ThreadPool pool(2U, 100U);
        for (int i = 0; i < 40; ++i) {
            auto opt = pool.try_submit([&executed]() {
                std::this_thread::sleep_for(1ms);
                executed.fetch_add(1, std::memory_order_relaxed);
            });
            ASSERT_TRUE(opt.has_value());
        }
        pool.shutdown(false);
        EXPECT_FALSE(pool.try_submit([]() { return 0; }).has_value());
        EXPECT_THROW((void)pool.submit([]() { return 0; }), std::runtime_error);
    }
    EXPECT_EQ(executed.load(), 40);
}

TEST(AsyncFanOutTest, RunsParallelFanOutWithoutDeadlockingMainWorkerPool) {
    ThreadPool main_pool(2U, 32U);
    AsyncFanOut fanout(6U);

    const std::vector<int> nodes{1, 2, 3};

    const auto start = std::chrono::steady_clock::now();
    std::latch parallel_check(3);
    const auto single_batch = fanout.fan_out(nodes, [&](int node_id) {
        parallel_check.arrive_and_wait();
        std::this_thread::sleep_for(60ms);
        return node_id * 100;
    });
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);

    ASSERT_EQ(single_batch.size(), 3U);
    EXPECT_EQ(single_batch[0], 100);
    EXPECT_EQ(single_batch[1], 200);
    EXPECT_EQ(single_batch[2], 300);
    EXPECT_LT(elapsed.count(), 170);

    std::vector<std::future<int>> outer_futures;
    for (int req = 0; req < 8; ++req) {
        outer_futures.push_back(main_pool.submit([&fanout, &nodes, req]() {
            const auto vals = fanout.fan_out(nodes, [req](int node_id) {
                std::this_thread::sleep_for(5ms);
                return req + node_id;
            });
            return std::accumulate(vals.begin(), vals.end(), 0);
        }));
    }

    const auto sums = when_all(outer_futures);
    ASSERT_EQ(sums.size(), 8U);
    for (int req = 0; req < 8; ++req) {
        EXPECT_EQ(sums[static_cast<std::size_t>(req)], 3 * req + 6);
    }
}