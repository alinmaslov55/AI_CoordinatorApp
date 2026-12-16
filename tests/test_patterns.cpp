#include <gtest/gtest.h>

#include "metaprogramming/monitoring_proxy.hpp"
#include "patterns/coordinator_facade.hpp"
#include "patterns/routing_strategy.hpp"

#include <atomic>
#include <chrono>
#include <latch>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace std::chrono_literals;
using namespace ai_coord::core;
using namespace ai_coord::concurrency;
using namespace ai_coord::meta;
using namespace ai_coord::patterns;

namespace {

class StubAIModel final : public IAIModel {
public:
    StubAIModel(
        std::string name,
        ResponseStatus status,
        double quality,
        std::chrono::milliseconds delay = 0ms,
        std::string error_msg = {})
        : name_(std::move(name)),
          status_(status),
          quality_(quality),
          delay_(delay),
          error_msg_(std::move(error_msg)) {}

    AIResponse generate(const AIRequest& req) override {
        calls_.fetch_add(1, std::memory_order_relaxed);
        if (delay_.count() > 0) {
            std::this_thread::sleep_for(delay_);
        }

        AIResponse res;
        res.request_id = req.request_id;
        res.status = status_;
        res.model_used = name_;
        res.latency_ms = delay_.count();
        res.quality_score = quality_;
        res.output = (status_ == ResponseStatus::Ok) ? ("[" + name_ + "] " + req.prompt) : "";
        res.error = error_msg_;
        return res;
    }

    ModelMetadata metadata() const override {
        return ModelMetadata{name_, "stub", "in-memory", 1};
    }

    [[nodiscard]] int call_count() const noexcept {
        return calls_.load(std::memory_order_relaxed);
    }

private:
    std::string name_;
    ResponseStatus status_;
    double quality_;
    std::chrono::milliseconds delay_;
    std::string error_msg_;
    std::atomic<int> calls_{0};
};

// Model controlabil cu barieră pentru testarea deterministă a backpressure-ului în Facade
class BlockingStubModel final : public IAIModel {
public:
    BlockingStubModel(std::latch& started, std::shared_future<void> release)
        : started_(started), release_(std::move(release)) {}

    AIResponse generate(const AIRequest& req) override {
        started_.count_down();
        release_.wait();
        AIResponse res;
        res.request_id = req.request_id;
        res.status = ResponseStatus::Ok;
        res.model_used = "blocking_stub";
        res.quality_score = 0.9;
        res.output = "done";
        return res;
    }

    ModelMetadata metadata() const override {
        return ModelMetadata{"blocking_stub", "stub", "in-memory", 1};
    }

private:
    std::latch& started_;
    std::shared_future<void> release_;
};

} // namespace

TEST(RoutingStrategyTest, RoundRobinDistributesRequestsEvenly) {
    ModelList models{
        std::make_shared<StubAIModel>("m1", ResponseStatus::Ok, 0.8),
        std::make_shared<StubAIModel>("m2", ResponseStatus::Ok, 0.8),
        std::make_shared<StubAIModel>("m3", ResponseStatus::Ok, 0.8)
    };

    RoundRobinStrategy rr;
    std::vector<std::string> sequence;
    for (int i = 0; i < 6; ++i) {
        const AIResponse res = rr.execute(AIRequest{.request_id = "r", .prompt = "hi"}, models);
        EXPECT_EQ(res.status, ResponseStatus::Ok);
        EXPECT_EQ(res.strategy_used, "round_robin");
        sequence.push_back(res.model_used);
    }

    const std::vector<std::string> expected{"m1", "m2", "m3", "m1", "m2", "m3"};
    EXPECT_EQ(sequence, expected);
}

TEST(RoutingStrategyTest, FailoverFallsBackToFirstHealthyModelAndReportsTotalFailure) {
    auto m1 = std::make_shared<StubAIModel>("primary", ResponseStatus::Error, 0.0, 0ms, "down");
    auto m2 = std::make_shared<StubAIModel>("secondary", ResponseStatus::Timeout, 0.0, 0ms, "timed out");
    auto m3 = std::make_shared<StubAIModel>("tertiary", ResponseStatus::Ok, 0.85);

    FailoverStrategy failover;
    const AIResponse res = failover.execute(
        AIRequest{.request_id = "fo-1", .prompt = "test"},
        ModelList{m1, m2, m3});

    EXPECT_EQ(res.status, ResponseStatus::Ok);
    EXPECT_EQ(res.model_used, "tertiary");
    EXPECT_EQ(res.strategy_used, "failover");
    EXPECT_EQ(m1->call_count(), 1);
    EXPECT_EQ(m2->call_count(), 1);
    EXPECT_EQ(m3->call_count(), 1);

    // Dacă toate modelele dau timeout, failover raportează Timeout
    const AIResponse all_timeout = failover.execute(
        AIRequest{.request_id = "fo-2", .prompt = "test"},
        ModelList{
            std::make_shared<StubAIModel>("t1", ResponseStatus::Timeout, 0.0, 0ms, "to1"),
            std::make_shared<StubAIModel>("t2", ResponseStatus::Timeout, 0.0, 0ms, "to2")
        });
    EXPECT_EQ(all_timeout.status, ResponseStatus::Timeout);
}

TEST(RoutingStrategyTest, BroadcastBestRunsInParallelAndSelectsOptimalViaRanges) {
    auto fanout = std::make_shared<AsyncFanOut>(4U);
    BroadcastBestStrategy broadcast(fanout);

    // m_fast: rapid dar calitate mai mică; m_accurate: cel mai bun scor; m_broken: eroare filtrată
    ModelList models{
        std::make_shared<StubAIModel>("m_fast", ResponseStatus::Ok, 0.72, 40ms),
        std::make_shared<StubAIModel>("m_accurate", ResponseStatus::Ok, 0.95, 70ms),
        std::make_shared<StubAIModel>("m_broken", ResponseStatus::Error, 1.0, 50ms, "boom")
    };

    const auto start = std::chrono::steady_clock::now();
    const AIResponse best = broadcast.execute(
        AIRequest{.request_id = "bc-1", .prompt = "explain ranges"},
        models);
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();

    EXPECT_EQ(best.status, ResponseStatus::Ok);
    EXPECT_EQ(best.model_used, "m_accurate");
    EXPECT_EQ(best.strategy_used, "broadcast_best");
    // Execuție paralelă: ~70ms, clar mai puțin decât suma (40 + 70 + 50 = 160ms)
    EXPECT_LT(elapsed_ms, 145);
}

TEST(CoordinatorFacadeTest, OrchestratesStrategiesCollectsProxyMetricsAndRejectsUnknownStrategy) {
    auto metrics = std::make_shared<MetricsCollector>();
    ModelList models{
        std::make_shared<MonitoringProxy<StubAIModel>>(
            std::make_unique<StubAIModel>("node_a", ResponseStatus::Ok, 0.75, 10ms),
            MonitoringProxy<StubAIModel>::ObserverList{metrics}),
        std::make_shared<MonitoringProxy<StubAIModel>>(
            std::make_unique<StubAIModel>("node_b", ResponseStatus::Ok, 0.96, 15ms),
            MonitoringProxy<StubAIModel>::ObserverList{metrics})
    };

    CoordinatorConfig cfg;
    cfg.worker_threads = 2;
    cfg.fanout_threads = 4;
    cfg.queue_capacity = 32;
    cfg.default_strategy = "round_robin";

    AICoordinatorFacade facade(cfg, std::move(models), metrics);

    auto f1 = facade.submit_async(AIRequest{.request_id = "1", .strategy = "", .prompt = "p1"});
    auto f2 = facade.submit_async(AIRequest{.request_id = "2", .strategy = "broadcast_best", .prompt = "p2"});
    auto f_bad = facade.submit_async(AIRequest{.request_id = "3", .strategy = "invalid_strat", .prompt = "p3"});

    const AIResponse r1 = f1.get();
    const AIResponse r2 = f2.get();
    const AIResponse r_bad = f_bad.get();

    EXPECT_EQ(r1.status, ResponseStatus::Ok);
    EXPECT_EQ(r1.strategy_used, "round_robin");

    EXPECT_EQ(r2.status, ResponseStatus::Ok);
    EXPECT_EQ(r2.strategy_used, "broadcast_best");
    EXPECT_EQ(r2.model_used, "node_b");

    EXPECT_EQ(r_bad.status, ResponseStatus::Error);
    EXPECT_NE(r_bad.error.find("Unknown routing strategy"), std::string::npos);

    // 1 apel din round_robin + 2 apeluri din broadcast_best = 3 apeluri monitorizate de Proxy
    const nlohmann::json report = facade.get_metrics_json();
    EXPECT_EQ(report.at("active_models").get<std::size_t>(), 2U);
    EXPECT_EQ(report.at("global").at("total_calls").get<std::uint64_t>(), 3U);
    EXPECT_EQ(report.at("global").at("ok_calls").get<std::uint64_t>(), 3U);
}

TEST(CoordinatorFacadeTest, ReturnsOverloadedStatusWhenQueueCapacityIsExceeded) {
    std::latch worker_started(1);
    std::promise<void> release_promise;
    auto release_future = release_promise.get_future().share();

    ModelList models{
        std::make_shared<BlockingStubModel>(worker_started, release_future)
    };

    CoordinatorConfig cfg;
    cfg.worker_threads = 1;
    cfg.fanout_threads = 2;
    cfg.queue_capacity = 1; // 1 task în execuție + maxim 1 task în coadă

    AICoordinatorFacade facade(cfg, std::move(models), std::make_shared<MetricsCollector>());

    auto f_running = facade.submit_async(AIRequest{.request_id = "run", .prompt = "a"});
    worker_started.wait();

    auto f_queued = facade.submit_async(AIRequest{.request_id = "q", .prompt = "b"});
    auto f_overloaded = facade.submit_async(AIRequest{.request_id = "drop", .prompt = "c"});

    // Respins imediat cu OVERLOADED fără blocare
    const AIResponse drop_res = f_overloaded.get();
    EXPECT_EQ(drop_res.status, ResponseStatus::Overloaded);
    EXPECT_EQ(drop_res.request_id, "drop");

    release_promise.set_value();
    EXPECT_EQ(f_running.get().status, ResponseStatus::Ok);
    EXPECT_EQ(f_queued.get().status, ResponseStatus::Ok);
}