#ifndef CONCURRENCY_THREADPOOL_HPP
#define CONCURRENCY_THREADPOOL_HPP

#include "concurrency/thread_safe_queue.hpp"

#include <atomic>
#include <concepts>
#include <cstddef>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace ai_coord::concurrency {

class MoveOnlyTask {
public:
    MoveOnlyTask() = default;
    MoveOnlyTask(MoveOnlyTask&&) noexcept = default;
    MoveOnlyTask& operator=(MoveOnlyTask&&) noexcept = default;
    MoveOnlyTask(const MoveOnlyTask&) = delete;
    MoveOnlyTask& operator=(const MoveOnlyTask&) = delete;

    template <typename Fn>
        requires (!std::same_as<std::remove_cvref_t<Fn>, MoveOnlyTask>) &&
                 std::invocable<std::decay_t<Fn>&>
    explicit MoveOnlyTask(Fn&& fn)
        : impl_(std::make_unique<Model<std::decay_t<Fn>>>(std::forward<Fn>(fn))) {}

    void operator()() {
        if (impl_) {
            impl_->invoke();
        }
    }

    explicit operator bool() const noexcept {
        return static_cast<bool>(impl_);
    }

private:
    struct Concept {
        virtual ~Concept() = default;
        virtual void invoke() = 0;
    };

    template <typename Fn>
    struct Model final : Concept {
        Fn fn;
        explicit Model(Fn&& f) : fn(std::move(f)) {}
        void invoke() override { fn(); }
    };

    std::unique_ptr<Concept> impl_;
};

class ThreadPool {
public:
    explicit ThreadPool(std::size_t thread_count, std::size_t queue_capacity = 0U);
    ~ThreadPool();

    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    template <typename Fn, typename... Args>
        requires std::invocable<Fn, Args...>
    auto try_submit(Fn&& fn, Args&&... args)
        -> std::optional<std::future<std::invoke_result_t<Fn, Args...>>> {

        using ReturnT = std::invoke_result_t<Fn, Args...>;
        auto bound = [f = std::forward<Fn>(fn),
                      tup = std::make_tuple(std::forward<Args>(args)...)]() mutable -> ReturnT {
            return std::apply(std::move(f), std::move(tup));
        };

        std::packaged_task<ReturnT()> task(std::move(bound));
        std::future<ReturnT> fut = task.get_future();

        if (!queue_.try_push(MoveOnlyTask(std::move(task)))) {
            return std::nullopt;
        }
        return fut;
    }

    template <typename Fn, typename... Args>
        requires std::invocable<Fn, Args...>
    auto submit(Fn&& fn, Args&&... args)
        -> std::future<std::invoke_result_t<Fn, Args...>> {

        using ReturnT = std::invoke_result_t<Fn, Args...>;
        auto bound = [f = std::forward<Fn>(fn),
                      tup = std::make_tuple(std::forward<Args>(args)...)]() mutable -> ReturnT {
            return std::apply(std::move(f), std::move(tup));
        };

        std::packaged_task<ReturnT()> task(std::move(bound));
        std::future<ReturnT> fut = task.get_future();

        if (!queue_.push(MoveOnlyTask(std::move(task)))) {
            throw std::runtime_error("ThreadPool is shutting down; task rejected");
        }
        return fut;
    }

    void shutdown(bool drop_pending = false);

    [[nodiscard]] std::size_t worker_count() const noexcept { return worker_count_; }
    [[nodiscard]] std::size_t queue_size() const { return queue_.size(); }
    [[nodiscard]] std::size_t queue_capacity() const noexcept { return queue_.capacity(); }
    [[nodiscard]] bool is_shutdown() const noexcept {
        return stopped_.load(std::memory_order_acquire);
    }

private:
    void worker_loop();

    std::size_t worker_count_;
    ThreadSafeQueue<MoveOnlyTask> queue_;
    std::atomic<bool> stopped_{false};
    std::vector<std::jthread> workers_;
};

} // namespace ai_coord::concurrency

#endif // CONCURRENCY_THREADPOOL_HPP