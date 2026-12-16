#include <gtest/gtest.h>

#include "core/concepts.hpp"
#include "metaprogramming/adapter_registry.hpp"
#include "metaprogramming/monitoring_proxy.hpp"
#include "patterns/observer.hpp"
#include "worker_server.hpp"

#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace ai_coord::core;
using namespace ai_coord::meta;
using namespace ai_coord::patterns;
using namespace ai_coord::worker;

namespace {

class MockConfigurableAdapter final : public IAIModel {
public:
    explicit MockConfigurableAdapter(const NodeConfig& cfg) : cfg_(cfg) {}

    AIResponse generate(const AIRequest& req) override {
        if (req.prompt == "THROW") {
            throw std::runtime_error("Simulated unexpected crash");
        }
        if (req.prompt == "SLOW") {
            std::this_thread::sleep_for(std::chrono::milliseconds{25});
        }
        if (req.prompt == "FAIL") {
            AIResponse err;
            err.request_id = req.request_id;
            err.status = ResponseStatus::Error;
            err.error = "Simulated error";
            return err;
        }

        AIResponse ok;
        ok.request_id = req.request_id;
        ok.status = ResponseStatus::Ok;
        ok.quality_score = 0.91;
        ok.output = "mock:" + req.prompt;
        return ok;
    }

    ModelMetadata metadata() const override {
        return ModelMetadata{cfg_.name, cfg_.adapter_type, "in-memory", cfg_.priority};
    }

private:
    NodeConfig cfg_;
};

static_assert(ConfigurableAIModel<MockConfigurableAdapter>);
static_assert(AIModelLike<MonitoringProxy<MockConfigurableAdapter>>);

const AutoRegister<MockConfigurableAdapter> kRegisterMock{"mock_test_adapter"};

} // namespace

TEST(MetaprogrammingTest, MonitoringProxyCapturesLatencyStatusAndExceptions) {
    auto collector = std::make_shared<MetricsCollector>();
    NodeConfig cfg{.name = "mock_1", .adapter_type = "mock_test_adapter", .port = 1, .priority = 1};

    MonitoringProxy<MockConfigurableAdapter> proxy(
        std::make_unique<MockConfigurableAdapter>(cfg),
        {collector});

    // 1. Apel reușit cu latență măsurabilă
    const AIResponse r1 = proxy.generate(AIRequest{.request_id = "r1", .prompt = "SLOW"});
    EXPECT_EQ(r1.status, ResponseStatus::Ok);
    EXPECT_EQ(r1.model_used, "mock_1");
    EXPECT_GE(r1.latency_ms, 20);

    // 2. Apel cu eroare logică
    const AIResponse r2 = proxy.generate(AIRequest{.request_id = "r2", .prompt = "FAIL"});
    EXPECT_EQ(r2.status, ResponseStatus::Error);

    // 3. Apel în care adaptorul aruncă excepție -> Proxy o convertește curat în ResponseStatus::Error
    const AIResponse r3 = proxy.generate(AIRequest{.request_id = "r3", .prompt = "THROW"});
    EXPECT_EQ(r3.status, ResponseStatus::Error);
    EXPECT_NE(r3.error.find("Simulated unexpected crash"), std::string::npos);

    const auto stats = collector->model_stats("mock_1");
    ASSERT_TRUE(stats.has_value());
    EXPECT_EQ(stats->total_calls, 3U);
    EXPECT_EQ(stats->ok_calls, 1U);
    EXPECT_EQ(stats->error_calls, 2U);
    EXPECT_GE(stats->p95_latency_ms, 20);

    const nlohmann::json report = collector->to_json(7U);
    EXPECT_EQ(report.at("queue_size").get<std::size_t>(), 7U);
    EXPECT_EQ(report.at("global").at("total_calls").get<std::uint64_t>(), 3U);
    EXPECT_EQ(report.at("models").at("mock_1").at("ok_calls").get<std::uint64_t>(), 1U);
}

TEST(MetaprogrammingTest, MetricsCollectorIsThreadSafeUnderConcurrentLoad) {
    MetricsCollector collector;
    constexpr int kThreads = 4;
    constexpr int kEventsPerThread = 250;

    {
        std::vector<std::jthread> threads;
        threads.reserve(kThreads);
        for (int t = 0; t < kThreads; ++t) {
            threads.emplace_back([&, t]() {
                for (int i = 0; i < kEventsPerThread; ++i) {
                    collector.on_call_completed(CallEvent{
                        .model_name = "node_" + std::to_string(t % 2),
                        .adapter_type = "openai",
                        .request_id = "req",
                        .status = (i % 10 == 0) ? ResponseStatus::Timeout : ResponseStatus::Ok,
                        .latency_ms = 10 + (i % 50)
                    });
                }
            });
        }
    }

    const auto global = collector.global_stats();
    EXPECT_EQ(global.total_calls, static_cast<std::uint64_t>(kThreads * kEventsPerThread));
    EXPECT_EQ(global.timeout_calls, static_cast<std::uint64_t>(kThreads * (kEventsPerThread / 10)));
    EXPECT_EQ(global.ok_calls, global.total_calls - global.timeout_calls);
    EXPECT_GT(global.p95_latency_ms, 0);
}

TEST(MetaprogrammingTest, RegistryAutoDiscoversBuiltinAndCustomAdapters) {
    const auto& registry = AdapterRegistry::instance();

    EXPECT_TRUE(registry.has_type("openai"));
    EXPECT_TRUE(registry.has_type("delimited_text"));
    EXPECT_TRUE(registry.has_type("compact_json"));
    EXPECT_TRUE(registry.has_type("mock_test_adapter"));
    EXPECT_FALSE(registry.has_type("non_existent_adapter"));

    NodeConfig bad_cfg{.name = "bad", .adapter_type = "non_existent_adapter", .port = 9999};
    EXPECT_THROW((void)registry.create_monitored(bad_cfg), std::invalid_argument);
}

TEST(MetaprogrammingTest, DynamicInstantiationFromJsonConnectsToLiveWorkerAndCollectsMetrics) {
    WorkerNodeServer live_node(WorkerNodeOptions{
        .host = "127.0.0.1", .port = 0, .name = "node_live_openai",
        .protocol = WorkerProtocol::OpenAI,
        .latency_ms = 15, .jitter_ms = 0, .quality = 0.88, .fail_rate = 0.0
    });
    live_node.start();

    const nlohmann::json cfg_json = {
        {"coordinator", {
            {"listen_port", 8080},
            {"queue_capacity", 64},
            {"worker_threads", 4},
            {"fanout_threads", 6},
            {"default_strategy", "round_robin"}
        }},
        {"models", nlohmann::json::array({
            {
                {"name", "disabled_node"},
                {"adapter_type", "compact_json"},
                {"host", "127.0.0.1"},
                {"port", 9999},
                {"priority", 1},
                {"enabled", false}
            },
            {
                {"name", "secondary_mock"},
                {"adapter_type", "mock_test_adapter"},
                {"host", "127.0.0.1"},
                {"port", 1},
                {"priority", 5},
                {"enabled", true}
            },
            {
                {"name", "primary_openai"},
                {"adapter_type", "openai"},
                {"host", "127.0.0.1"},
                {"port", live_node.bound_port()},
                {"priority", 2},
                {"enabled", true}
            }
        })}
    };

    const AppConfig app_cfg = parse_app_config(cfg_json);
    auto collector = std::make_shared<MetricsCollector>();
    const auto models = AdapterRegistry::instance().create_all_enabled(app_cfg.models, {collector});

    // Disabled node exclus, iar cele 2 active ordonate după prioritate (2 apoi 5)
    ASSERT_EQ(models.size(), 2U);
    EXPECT_EQ(models[0]->metadata().name, "primary_openai");
    EXPECT_EQ(models[1]->metadata().name, "secondary_mock");

    const AIResponse res = models[0]->generate(AIRequest{
        .request_id = "dyn-1",
        .client_id = "test",
        .prompt = "Hello dynamic factory!",
        .timeout_ms = 1000
    });

    EXPECT_EQ(res.status, ResponseStatus::Ok) << res.error;
    EXPECT_NEAR(res.quality_score, 0.88, 1e-3);

    const auto stats = collector->model_stats("primary_openai");
    ASSERT_TRUE(stats.has_value());
    EXPECT_EQ(stats->total_calls, 1U);
    EXPECT_EQ(stats->ok_calls, 1U);
}