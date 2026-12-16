#include "concurrency/thread_pool.hpp"

#include <algorithm>

namespace ai_coord::concurrency {

ThreadPool::ThreadPool(std::size_t thread_count, std::size_t queue_capacity)
    : worker_count_(std::max<std::size_t>(1U, thread_count)),
      queue_(queue_capacity) {

    workers_.reserve(worker_count_);
    for (std::size_t i = 0; i < worker_count_; ++i) {
        workers_.emplace_back([this]() {
            worker_loop();
        });
    }
}

ThreadPool::~ThreadPool() {
    shutdown(false);
}

void ThreadPool::shutdown(bool drop_pending) {
    if (stopped_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    queue_.shutdown(drop_pending);
    for (auto& worker : workers_) {
        if (worker.joinable()) {
            worker.join();
        }
    }
    workers_.clear();
}

void ThreadPool::worker_loop() {
    while (auto task = queue_.pop()) {
        try {
            (*task)();
        } catch (...) {
            // contra std::terminate
        }
    }
}

} // namespace ai_coord::concurrency