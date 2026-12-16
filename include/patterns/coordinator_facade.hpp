#pragma once

#include "concurrency/async_fanout.hpp"
#include "concurrency/thread_pool.hpp"
#include "core/types.hpp"
#include "metaprogramming/adapter_registry.hpp"
#include "patterns/observer.hpp"
#include "patterns/routing_strategy.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace ai_coord::patterns {

class AICoordinatorFacade {
public:
    explicit AICoordinatorFacade(
        const meta::AppConfig& app_config,
        bool enable_console_logging = false);

    AICoordinatorFacade(
        core::CoordinatorConfig coordinator_config,
        ModelList models,
        std::shared_ptr<MetricsCollector> metrics);

    ~AICoordinatorFacade();

    AICoordinatorFacade(const AICoordinatorFacade&) = delete;
    AICoordinatorFacade& operator=(const AICoordinatorFacade&) = delete;

    void register_strategy(std::shared_ptr<IRoutingStrategy> strategy);

    [[nodiscard]] std::future<core::AIResponse> submit_async(core::AIRequest request);
    [[nodiscard]] nlohmann::json get_metrics_json() const;

    void shutdown(bool drop_pending = false);

    [[nodiscard]] std::size_t model_count() const noexcept { return models_.size(); }
    [[nodiscard]] std::size_t queue_size() const { return worker_pool_.queue_size(); }
    [[nodiscard]] const core::CoordinatorConfig& config() const noexcept { return config_; }

private:
    void register_default_strategies();
    [[nodiscard]] std::shared_ptr<IRoutingStrategy> resolve_strategy(const std::string& requested) const;
    [[nodiscard]] static std::future<core::AIResponse> make_ready_future(core::AIResponse response);

    core::CoordinatorConfig config_;
    std::shared_ptr<MetricsCollector> metrics_;
    ModelList models_;
    std::shared_ptr<concurrency::AsyncFanOut> fanout_;
    mutable std::mutex strategies_mutex_;
    std::unordered_map<std::string, std::shared_ptr<IRoutingStrategy>> strategies_;
    concurrency::ThreadPool worker_pool_;
};

} // namespace ai_coord::patterns