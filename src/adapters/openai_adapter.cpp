#include "adapters/openai_adapter.hpp"
#include "network/tcp_client.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>

namespace ai_coord::adapters {

namespace {

std::chrono::milliseconds effective_io_timeout(
    const core::NodeConfig& cfg,
    const core::AIRequest& req) {

    const std::uint32_t ms = (req.timeout_ms > 0U)
        ? std::min(cfg.io_timeout_ms, req.timeout_ms)
        : cfg.io_timeout_ms;
    return std::chrono::milliseconds{ms};
}

core::ResponseStatus map_io_error(net::IoError err) {
    return (err == net::IoError::Timeout)
        ? core::ResponseStatus::Timeout
        : core::ResponseStatus::Error;
}

} // namespace

OpenAIStyleAdapter::OpenAIStyleAdapter(const core::NodeConfig& config)
    : config_(config) {}

core::ModelMetadata OpenAIStyleAdapter::metadata() const {
    return core::ModelMetadata {
        config_.name,
        config_.adapter_type,
        config_.host + ":" + std::to_string(config_.port),
        config_.priority
    };
}

core::AIResponse OpenAIStyleAdapter::generate(const core::AIRequest& request) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();

    core::AIResponse response;
    response.request_id = request.request_id;
    response.model_used = config_.name;

    auto finish = [&](core::ResponseStatus status, std::string err_msg = {}) {
        response.status = status;
        response.error = std::move(err_msg);
        response.latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now() - start
        ).count();
        return response;
    };

    const auto io_timeout = effective_io_timeout(config_, request);
    const auto connect_timeout = std::min(
        std::chrono::milliseconds{config_.connect_timeout_ms},
        io_timeout
    );

    net::TcpClient client;
    if (const auto conn = client.connect(config_.host, config_.port, connect_timeout); !conn.ok()) {
        return finish(map_io_error(conn.error), "Connect failed: " + conn.message);
    }

    const nlohmann::json wire_req = {
        {"messages", nlohmann::json::array({
            {{"role", "user"}, {"content", request.prompt}}
        })},
        {"max_tokens", 256}
    };

    if (const auto sent = client.send_frame(wire_req.dump(), io_timeout); !sent.ok()) {
        return finish(map_io_error(sent.error), "Send failed: " + sent.message);
    }


    const auto recv = client.recv_frame(io_timeout);
    if (!recv.ok()) {
        return finish(map_io_error(recv.error), "Recv failed: " + recv.message);
    }

    try {
        const auto parsed = nlohmann::json::parse(recv.value);
        if (parsed.contains("error") && !parsed.at("error").is_null()) {
            return finish(core::ResponseStatus::Error, parsed.at("error").get<std::string>());
        }

        const auto& choices = parsed.at("choices");
        if (!choices.is_array() || choices.empty()) {
            return finish(core::ResponseStatus::Error, "OpenAI response has empty choices");
        }

        response.output = choices.at(0).at("text").get<std::string>();
        response.quality_score = choices.at(0).value("confidence", 0.0);
        return finish(core::ResponseStatus::Ok);
    } catch (const nlohmann::json::exception& ex) {
        return finish(core::ResponseStatus::Error, std::string("Invalid OpenAI JSON: ") + ex.what());
    }
}

} // namespace ai_coord::adapters