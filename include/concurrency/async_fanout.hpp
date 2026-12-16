#ifndef CONCURRENCY_ASYNC_FANOUT_HPP
#define CONCURRENCY_ASYNC_FANOUT_HPP

#include "concurrency/thread_pool.hpp"

#include <concepts>
#include <cstddef>
#include <future>
#include <type_traits>
#include <utility>
#include <vector>

namespace ai_coord::concurrency {

template <typename T>
[[nodiscard]] std::vector<T> when_all(std::vector<std::future<T>>& futures) {
    std::vector<T> results;
    results.reserve(futures.size());
    for (auto& fut : futures) {
        results.push_back(fut.get());
    }
    return results;
}

class AsyncFanOut {
public:
    explicit AsyncFanOut(std::size_t fanout_threads)
        : pool_(fanout_threads, 0U) {}

    AsyncFanOut(const AsyncFanOut&) = delete;
    AsyncFanOut& operator=(const AsyncFanOut&) = delete;

    template <typename ItemT, typename Fn>
        requires std::invocable<const Fn&, const ItemT&>
    [[nodiscard]] auto fan_out(const std::vector<ItemT>& items, const Fn& fn)
        -> std::vector<std::remove_cvref_t<std::invoke_result_t<const Fn&, const ItemT&>>> {

        using ResultT = std::remove_cvref_t<std::invoke_result_t<const Fn&, const ItemT&>>;
        if (items.empty()) {
            return {};
        }

        std::vector<std::future<ResultT>> futures;
        futures.reserve(items.size());

        for (const auto& item : items) {
            futures.push_back(pool_.submit([&fn, &item]() -> ResultT {
                return fn(item);
            }));
        }

        return when_all(futures);
    }

    void shutdown(bool drop_pending = false) {
        pool_.shutdown(drop_pending);
    }

    [[nodiscard]] std::size_t thread_count() const noexcept {
        return pool_.worker_count();
    }

private:
    ThreadPool pool_;
};

} // namespace ai_coord::concurrency

#endif // CONCURRENCY_ASYNC_FANOUT_HPP