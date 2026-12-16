#ifndef CONCURRENCY_THREADSAFEQUEUE_HPP
#define CONCURRENCY_THREADSAFEQUEUE_HPP

#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <optional>
#include <queue>
#include <utility>

namespace ai_coord::concurrency {

template <typename T>
class ThreadSafeQueue {
public:
    explicit ThreadSafeQueue(std::size_t max_capacity = 0U) noexcept
        : max_capacity_(max_capacity) {}

    ThreadSafeQueue(const ThreadSafeQueue&) = delete;
    ThreadSafeQueue& operator=(const ThreadSafeQueue&) = delete;

    [[nodiscard]] bool try_push(T item) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (shutdown_ || (max_capacity_ > 0U && queue_.size() >= max_capacity_)) {
                return false;
            }
            queue_.push(std::move(item));
        }
        not_empty_cv_.notify_one();
        return true;
    }

    [[nodiscard]] bool push(T item) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            not_full_cv_.wait(lock, [this]() {
                return shutdown_ || max_capacity_ == 0U || queue_.size() < max_capacity_;
            });
            if (shutdown_) {
                return false;
            }
            queue_.push(std::move(item));
        }
        not_empty_cv_.notify_one();
        return true;
    }

    [[nodiscard]] std::optional<T> pop() {
        std::optional<T> item;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            not_empty_cv_.wait(lock, [this]() {
                return shutdown_ || !queue_.empty();
            });
            if (queue_.empty()) {
                return std::nullopt;
            }
            item.emplace(std::move(queue_.front()));
            queue_.pop();
        }
        not_full_cv_.notify_one();
        return item;
    }

    void shutdown(bool drop_pending = false) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            shutdown_ = true;
            if (drop_pending) {
                std::queue<T> empty;
                queue_.swap(empty);
            }
        }
        not_empty_cv_.notify_all();
        not_full_cv_.notify_all();
    }

    [[nodiscard]] std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return queue_.size();
    }

    [[nodiscard]] std::size_t capacity() const noexcept {
        return max_capacity_;
    }

    [[nodiscard]] bool is_shutdown() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return shutdown_;
    }

private:
    std::size_t max_capacity_;
    mutable std::mutex mutex_;
    std::condition_variable not_empty_cv_;
    std::condition_variable not_full_cv_;
    std::queue<T> queue_;
    bool shutdown_{false};
};

} // namespace ai_coord::concurrency

#endif // CONCURRENCY_THREADSAFEQUEUE_HPP