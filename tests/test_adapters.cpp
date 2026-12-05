#include <gtest/gtest.h>

#include "adapters/compact_json_adapter.hpp"
#include "adapters/delimited_text_adapter.hpp"
#include "adapters/openai_adapter.hpp"
#include "core/concepts.hpp"
#include "worker_server.hpp"

#include <memory>
#include <vector>

using namespace ai_coord::core;
using namespace ai_coord::adapters;
using namespace ai_coord::worker;

static_assert(ConfigurableAIModel<OpenAIStyleAdapter>);
static_assert(ConfigurableAIModel<DelimitedTextAdapter>);
static_assert(ConfigurableAIModel<CompactJsonAdapter>);

TEST(AdaptersIntegrationTest, AllThreeHeterogeneousProtocolsWorkUniformlyViaIAIModel) {
    WorkerNodeServer node1(WorkerNodeOptions{
        .host = "127.0.0.1", .port = 0, .name = "node_fast",
        .protocol = WorkerProtocol::OpenAI,
        .latency_ms = 10, .jitter_ms = 0, .quality = 0.78, .fail_rate = 0.0
    });
    WorkerNodeServer node2(WorkerNodeOptions{
        .host = "127.0.0.1", .port = 0, .name = "node_accurate",
        .protocol = WorkerProtocol::DelimitedText,
        .latency_ms = 15, .jitter_ms = 0, .quality = 0.95, .fail_rate = 0.0
    });
    WorkerNodeServer node3(WorkerNodeOptions{
        .host = "127.0.0.1", .port = 0, .name = "node_backup",
        .protocol = WorkerProtocol::CompactJson,
        .latency_ms = 10, .jitter_ms = 0, .quality = 0.85, .fail_rate = 0.0
    });

    node1.start();
    node2.start();
    node3.start();

    std::vector<std::unique_ptr<IAIModel>> models;
    models.push_back(std::make_unique<OpenAIStyleAdapter>(NodeConfig{
        .name = "node_fast", .adapter_type = "openai",
        .host = "127.0.0.1", .port = node1.bound_port(), .priority = 1
    }));
    models.push_back(std::make_unique<DelimitedTextAdapter>(NodeConfig{
        .name = "node_accurate", .adapter_type = "delimited_text",
        .host = "127.0.0.1", .port = node2.bound_port(), .priority = 2
    }));
    models.push_back(std::make_unique<CompactJsonAdapter>(NodeConfig{
        .name = "node_backup", .adapter_type = "compact_json",
        .host = "127.0.0.1", .port = node3.bound_port(), .priority = 3
    }));

    AIRequest req;
    req.request_id = "req-poly-1";
    req.client_id = "test_suite";
    // Include intenționat caractere speciale: '|', '\n', '\\' și diacritice
    req.prompt = "Explică polimorfismul | linia 1\nlinia 2 \\ C++20";
    req.timeout_ms = 1500;

    const std::vector<double> expected_scores{0.78, 0.95, 0.85};
    for (std::size_t i = 0; i < models.size(); ++i) {
        const AIResponse res = models[i]->generate(req);
        EXPECT_EQ(res.status, ResponseStatus::Ok) << "Error: " << res.error;
        EXPECT_EQ(res.request_id, req.request_id);
        EXPECT_EQ(res.model_used, models[i]->metadata().name);
        EXPECT_NEAR(res.quality_score, expected_scores[i], 1e-3);
        EXPECT_NE(res.output.find(req.prompt), std::string::npos);
    }

    EXPECT_EQ(node1.requests_served(), 1U);
    EXPECT_EQ(node2.requests_served(), 1U);
    EXPECT_EQ(node3.requests_served(), 1U);
}

TEST(AdaptersIntegrationTest, HandlesSimulatedWorkerFailureCleanly) {
    WorkerNodeServer failing_node(WorkerNodeOptions{
        .host = "127.0.0.1", .port = 0, .name = "node_broken",
        .protocol = WorkerProtocol::CompactJson,
        .latency_ms = 5, .jitter_ms = 0, .quality = 0.80, .fail_rate = 1.0
    });
    failing_node.start();

    CompactJsonAdapter adapter(NodeConfig{
        .name = "node_broken", .adapter_type = "compact_json",
        .host = "127.0.0.1", .port = failing_node.bound_port(), .priority = 1
    });

    AIRequest req{.request_id = "req-fail", .client_id = "test", .prompt = "hello", .timeout_ms = 1000};
    const AIResponse res = adapter.generate(req);

    EXPECT_EQ(res.status, ResponseStatus::Error);
    EXPECT_FALSE(res.error.empty());
}

TEST(AdaptersIntegrationTest, HandlesSlowNodeTimeoutAndConnectionRefused) {
    WorkerNodeServer slow_node(WorkerNodeOptions{
        .host = "127.0.0.1", .port = 0, .name = "node_slow",
        .protocol = WorkerProtocol::OpenAI,
        .latency_ms = 600, .jitter_ms = 0, .quality = 0.90, .fail_rate = 0.0
    });
    slow_node.start();

    OpenAIStyleAdapter slow_adapter(NodeConfig{
        .name = "node_slow", .adapter_type = "openai",
        .host = "127.0.0.1", .port = slow_node.bound_port(),
        .priority = 1, .connect_timeout_ms = 500, .io_timeout_ms = 120
    });

    AIRequest req{.request_id = "req-timeout", .client_id = "test", .prompt = "wait", .timeout_ms = 120};
    const AIResponse timeout_res = slow_adapter.generate(req);
    EXPECT_EQ(timeout_res.status, ResponseStatus::Timeout);

    // Oprim nodul și verificăm ConnectionRefused
    const auto dead_port = slow_node.bound_port();
    slow_node.stop();

    OpenAIStyleAdapter dead_adapter(NodeConfig{
        .name = "node_dead", .adapter_type = "openai",
        .host = "127.0.0.1", .port = dead_port,
        .priority = 1, .connect_timeout_ms = 300, .io_timeout_ms = 300
    });
    const AIResponse dead_res = dead_adapter.generate(req);
    EXPECT_EQ(dead_res.status, ResponseStatus::Error);
}