#ifndef CORE_TYPES_HPP
#define CORE_TYPES_HPP

#include <nlohmann/json.hpp>

#include <cstring>
#include <string>
#include <string_view>

namespace ai_coord::core {

enum class ResponseStatus {
    Ok,
    Error,
    Timeout,
    Overloaded
};

struct AIRequest{
    std::string request_id;
    std::string client_id;
    std::string strategy{"round_robin"};
    std::string prompt;
    std::uint32_t timeout_ms{2000};
};

struct AIResponse {
    std::string request_id;
    ResponseStatus status{ResponseStatus::Error};
    std::string model_used;
    std::string strategy_used;
    std::int64_t latency_ms{0};
    double quality_score{0.0};
    std::string output;
    std::string error;
};

struct ModelMetadata {
    std::string name;
    std::string adapter_type;
    std::string endpoint;
    int priority{0};
};

struct NodeConfig {
    std::string name;
    std::string adapter_type;
    std::string host{"127.0.0.1"};
    std::uint16_t port{0};
    int priority{0};
    std::uint32_t connect_timeout_ms{500};
    std::uint32_t io_timeout_ms{2000};
    bool enabled{true};
};

struct CoordinatorConfig {
    std::string listen_host{"0.0.0.0"};
    std::uint16_t listen_port{8080};
    std::size_t queue_capacity{128};
    std::size_t worker_threads{4};
    std::size_t fanout_threads{6};
    std::string default_strategy{"round_robin"};
};

std::string to_string(ResponseStatus status);
ResponseStatus status_from_string(std::string_view value);

// Serializare / deserializare nlohmann::json (ADL)
void to_json(nlohmann::json& j, const AIRequest& req);
void from_json(const nlohmann::json& j, AIRequest& req);

void to_json(nlohmann::json& j, const AIResponse& res);
void from_json(const nlohmann::json& j, AIResponse& res);

void to_json(nlohmann::json& j, const NodeConfig& cfg);
void from_json(const nlohmann::json& j, NodeConfig& cfg);

void to_json(nlohmann::json& j, const CoordinatorConfig& cfg);
void from_json(const nlohmann::json& j, CoordinatorConfig& cfg);

} // namespace ai_coord::core

#endif // CORE_TYPES_HPP