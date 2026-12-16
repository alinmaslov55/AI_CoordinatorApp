#include "patterns/coordinator_facade.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

namespace ai_coord::patterns {

namespace {

ModelList build_models_from_config(
    const meta::AppConfig& app_config,
    const std::shared_ptr<MetricsCollector>& metrics,
    bool enable_console_logging) {

    meta::AdapterRegistry::ObserverList observers;
    observers.push_back(metrics);
    if (enable_console_logging) {
        observers.push_back(std::make_shared<ConsoleLoggerObserver>(true));
    }
    return meta::AdapterRegistry::instance().create_all_enabled(app_config.models, observers);
}

} // namespace

AICoordinatorFacade::AICoordinatorFacade(
    const meta::AppConfig& app_config,
    bool enable_console_logging)
    : config_(app_config.coordinator),
      metrics_(std::make_shared<MetricsCollector>()),
      models_(build_models_from_config(app_config, metrics_, enable_console_logging)),
      fanout_(std::make_shared<concurrency::AsyncFanOut>(config_.fanout_threads)),
      worker_pool_(config_.worker_threads, config_.queue_capacity) {

    register_default_strategies();
}

AICoordinatorFacade::AICoordinatorFacade(
    core::CoordinatorConfig coordinator_config,
    ModelList models,
    std::shared_ptr<MetricsCollector> metrics)
    : config_(std::move(coordinator_config)),
      metrics_(metrics ? std::move(metrics) : std::make_shared<MetricsCollector>()),
      models_(std::move(models)),
      fanout_(std::make_shared<concurrency::AsyncFanOut>(config_.fanout_threads)),
      worker_pool_(config_.worker_threads, config_.queue_capacity) {

    register_default_strategies();
}

AICoordinatorFacade::~AICoordinatorFacade() {
    shutdown(false);
}

void AICoordinatorFacade::register_default_strategies() {
    register_strategy(std::make_shared<RoundRobinStrategy>());
    register_strategy(std::make_shared<FailoverStrategy>());
    register_strategy(std::make_shared<BroadcastBestStrategy>(fanout_));
}

void AICoordinatorFacade::register_strategy(std::shared_ptr<IRoutingStrategy> strategy) {
    if (!strategy) {
        throw std::invalid_argument("Strategy must not be null");
    }
    std::lock_guard<std::mutex> lock(strategies_mutex_);
    strategies_[strategy->name()] = std::move(strategy);
}

std::shared_ptr<IRoutingStrategy> AICoordinatorFacade::resolve_strategy(
    const std::string& requested) const {

    const std::string& key = requested.empty() ? config_.default_strategy : requested;
    std::lock_guard<std::mutex> lock(strategies_mutex_);
    const auto it = strategies_.find(key);
    if (it == strategies_.end()) {
        return nullptr;
    }
    return it->second;
}

std::future<core::AIResponse> AICoordinatorFacade::make_ready_future(core::AIResponse response) {
    std::promise<core::AIResponse> promise;
    promise.set_value(std::move(response));
    return promise.get_future();
}

std::future<core::AIResponse> AICoordinatorFacade::submit_async(core::AIRequest request) {
    if (request.strategy.empty()) {
        request.strategy = config_.default_strategy;
    }

    auto strategy = resolve_strategy(request.strategy);
    if (!strategy) {
        core::AIResponse err;
        err.request_id = request.request_id;
        err.status = core::ResponseStatus::Error;
        err.strategy_used = request.strategy;
        err.error = "Unknown routing strategy: '" + request.strategy + "'";
        return make_ready_future(std::move(err));
    }

    if (worker_pool_.is_shutdown()) {
        core::AIResponse err;
        err.request_id = request.request_id;
        err.status = core::ResponseStatus::Error;
        err.strategy_used = strategy->name();
        err.error = "Coordinator is shutting down";
        return make_ready_future(std::move(err));
    }

    const std::string req_id = request.request_id;
    const std::string strat_name = strategy->name();

    auto maybe_future = worker_pool_.try_submit(
        [this, strat = std::move(strategy), req = std::move(request)]() mutable -> core::AIResponse {
            return strat->execute(req, models_);
        });

    if (!maybe_future.has_value()) {
        core::AIResponse overloaded;
        overloaded.request_id = req_id;
        overloaded.status = core::ResponseStatus::Overloaded;
        overloaded.strategy_used = strat_name;
        overloaded.error = "Request queue is full (backpressure active)";
        return make_ready_future(std::move(overloaded));
    }

    return std::move(*maybe_future);
}

nlohmann::json AICoordinatorFacade::get_metrics_json() const {
    nlohmann::json report = metrics_->to_json(worker_pool_.queue_size());
    report["queue_capacity"] = worker_pool_.queue_capacity();
    report["worker_threads"] = worker_pool_.worker_count();
    report["fanout_threads"] = fanout_->thread_count();
    report["active_models"] = models_.size();
    report["default_strategy"] = config_.default_strategy;

    std::vector<std::string> strategy_names;
    {
        std::lock_guard<std::mutex> lock(strategies_mutex_);
        strategy_names.reserve(strategies_.size());
        for (const auto& [name, _] : strategies_) {
            strategy_names.push_back(name);
        }
    }
    std::sort(strategy_names.begin(), strategy_names.end());
    report["available_strategies"] = std::move(strategy_names);

    return report;
}

void AICoordinatorFacade::shutdown(bool drop_pending) {
    worker_pool_.shutdown(drop_pending);
    if (fanout_) {
        fanout_->shutdown(drop_pending);
    }
}

} // namespace ai_coord::patterns