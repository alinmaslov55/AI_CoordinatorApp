#include "metaprogramming/adapter_registry.hpp"

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace ai_coord::meta {

AdapterRegistry& AdapterRegistry::instance() {
    static AdapterRegistry registry;
    return registry;
}

void AdapterRegistry::register_creator(std::string adapter_type, CreatorFn creator) {
    if (adapter_type.empty() || !creator) {
        throw std::invalid_argument("Adapter type and creator must be non-empty");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    creators_[std::move(adapter_type)] = std::move(creator);
}

bool AdapterRegistry::has_type(const std::string& adapter_type) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return creators_.contains(adapter_type);
}

std::vector<std::string> AdapterRegistry::registered_types() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<std::string> keys;
    keys.reserve(creators_.size());
    for (const auto& [key, _] : creators_) {
        keys.push_back(key);
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

std::shared_ptr<core::IAIModel> AdapterRegistry::create_monitored(
    const core::NodeConfig& config,
    ObserverList observers) const {

    CreatorFn creator;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = creators_.find(config.adapter_type);
        if (it == creators_.end()) {
            throw std::invalid_argument(
                "Unknown adapter_type in configuration: '" + config.adapter_type + "'");
        }
        creator = it->second;
    }

    return creator(config, std::move(observers));
}

std::vector<std::shared_ptr<core::IAIModel>> AdapterRegistry::create_all_enabled(
    const std::vector<core::NodeConfig>& configs,
    const ObserverList& observers) const {

    std::vector<core::NodeConfig> enabled;
    enabled.reserve(configs.size());
    for (const auto& cfg : configs) {
        if (cfg.enabled) {
            enabled.push_back(cfg);
        }
    }

    std::stable_sort(
        enabled.begin(),
        enabled.end(),
        [](const core::NodeConfig& a, const core::NodeConfig& b) {
            return a.priority < b.priority;
        });

    std::vector<std::shared_ptr<core::IAIModel>> models;
    models.reserve(enabled.size());
    for (const auto& cfg : enabled) {
        models.push_back(create_monitored(cfg, observers));
    }
    return models;
}

AppConfig parse_app_config(const nlohmann::json& j) {
    AppConfig config;
    if (j.contains("coordinator")) {
        config.coordinator = j.at("coordinator").get<core::CoordinatorConfig>();
    }
    if (j.contains("models")) {
        config.models = j.at("models").get<std::vector<core::NodeConfig>>();
    }
    return config;
}

AppConfig load_app_config_from_file(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in.is_open()) {
        throw std::runtime_error("Failed to open config file: " + path.string());
    }
    nlohmann::json parsed;
    in >> parsed;
    return parse_app_config(parsed);
}

} // namespace ai_coord::meta