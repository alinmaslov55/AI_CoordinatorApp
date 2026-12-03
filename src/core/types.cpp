#include "core/types.hpp"

namespace ai_coord::core {

std::string to_string(ResponseStatus status) {
    switch (status) {
        case ResponseStatus::Ok:         return "OK";
        case ResponseStatus::Error:      return "ERROR";
        case ResponseStatus::Timeout:    return "TIMEOUT";
        case ResponseStatus::Overloaded: return "OVERLOADED";
    }
    return "ERROR";
}

ResponseStatus status_from_string(std::string_view value) {
    if (value == "OK")         return ResponseStatus::Ok;
    if (value == "TIMEOUT")    return ResponseStatus::Timeout;
    if (value == "OVERLOADED") return ResponseStatus::Overloaded;
    return ResponseStatus::Error;
}

void to_json(nlohmann::json& j, const AIRequest& req) {
    j = nlohmann::json{
        {"type", "GENERATE"},
        {"request_id", req.request_id},
        {"client_id", req.client_id},
        {"strategy", req.strategy},
        {"prompt", req.prompt},
        {"timeout_ms", req.timeout_ms}
    };
}

void from_json(const nlohmann::json& j, AIRequest& req) {
    req.request_id = j.value("request_id", "");
    req.client_id  = j.value("client_id", "unknown");
    req.strategy   = j.value("strategy", "round_robin");
    req.prompt     = j.at("prompt").get<std::string>();
    req.timeout_ms = j.value("timeout_ms", 2000U);
}

void to_json(nlohmann::json& j, const AIResponse& res) {
    j = nlohmann::json{
        {"request_id", res.request_id},
        {"status", to_string(res.status)},
        {"model_used", res.model_used},
        {"strategy_used", res.strategy_used},
        {"latency_ms", res.latency_ms},
        {"quality_score", res.quality_score},
        {"output", res.output},
        {"error", res.error}
    };
}

void from_json(const nlohmann::json& j, AIResponse& res) {
    res.request_id    = j.value("request_id", "");
    res.status        = status_from_string(j.value("status", "ERROR"));
    res.model_used    = j.value("model_used", "");
    res.strategy_used = j.value("strategy_used", "");
    res.latency_ms    = j.value("latency_ms", std::int64_t{0});
    res.quality_score = j.value("quality_score", 0.0);
    res.output        = j.value("output", "");
    res.error         = j.value("error", "");
}

void to_json(nlohmann::json& j, const NodeConfig& cfg) {
    j = nlohmann::json{
        {"name", cfg.name},
        {"adapter_type", cfg.adapter_type},
        {"host", cfg.host},
        {"port", cfg.port},
        {"priority", cfg.priority},
        {"connect_timeout_ms", cfg.connect_timeout_ms},
        {"io_timeout_ms", cfg.io_timeout_ms},
        {"enabled", cfg.enabled}
    };
}

void from_json(const nlohmann::json& j, NodeConfig& cfg) {
    cfg.name               = j.at("name").get<std::string>();
    cfg.adapter_type       = j.at("adapter_type").get<std::string>();
    cfg.host               = j.value("host", "127.0.0.1");
    cfg.port               = j.at("port").get<std::uint16_t>();
    cfg.priority           = j.value("priority", 0);
    cfg.connect_timeout_ms = j.value("connect_timeout_ms", 500U);
    cfg.io_timeout_ms      = j.value("io_timeout_ms", 2000U);
    cfg.enabled            = j.value("enabled", true);
}

void to_json(nlohmann::json& j, const CoordinatorConfig& cfg) {
    j = nlohmann::json{
        {"listen_host", cfg.listen_host},
        {"listen_port", cfg.listen_port},
        {"queue_capacity", cfg.queue_capacity},
        {"worker_threads", cfg.worker_threads},
        {"fanout_threads", cfg.fanout_threads},
        {"default_strategy", cfg.default_strategy}
    };
}

void from_json(const nlohmann::json& j, CoordinatorConfig& cfg) {
    cfg.listen_host      = j.value("listen_host", "0.0.0.0");
    cfg.listen_port      = j.value("listen_port", static_cast<std::uint16_t>(8080));
    cfg.queue_capacity   = j.value("queue_capacity", std::size_t{128});
    cfg.worker_threads   = j.value("worker_threads", std::size_t{4});
    cfg.fanout_threads   = j.value("fanout_threads", std::size_t{6});
    cfg.default_strategy = j.value("default_strategy", "round_robin");
}

} // ai_coord::core