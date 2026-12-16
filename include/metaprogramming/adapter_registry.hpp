#ifndef METAPROGRAMMING_ADAPTER_REGISTRY_HPP
#define METAPROGRAMMING_ADAPTER_REGISTRY_HPP

#include "core/concepts.hpp"
#include "core/i_ai_model.hpp"
#include "core/types.hpp"
#include "metaprogramming/monitoring_proxy.hpp"
#include "patterns/observer.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace ai_coord::meta {

struct AppConfig {
    core::CoordinatorConfig coordinator;
    std::vector<core::NodeConfig> models;
};

class AdapterRegistry {
public:
    using ObserverList = std::vector<std::shared_ptr<patterns::IMetricsObserver>>;
    using CreatorFn = std::function<std::shared_ptr<core::IAIModel>(
        const core::NodeConfig&,
        ObserverList)>;

    static AdapterRegistry& instance();

    void register_creator(std::string adapter_type, CreatorFn creator);

    template <core::ConfigurableAIModel AdapterT>
    void register_type(std::string adapter_type){
        register_creator(
            std::move(adapter_type),
            [](const core::NodeConfig& cfg, ObserverList observers) -> std::shared_ptr<core::IAIModel> {
                auto raw_adapter = std::make_unique<AdapterT>(cfg);

                return std::make_shared<MonitoringProxy<AdapterT>>(
                    std::move(raw_adapter),
                    std::move(observers));
            });
    }

    [[nodiscard]]
    bool has_type(const std::string& adapter_type) const;
    [[nodiscard]]
    std::vector<std::string> registered_types() const;

    [[nodiscard]]
    std::shared_ptr<core::IAIModel> create_monitored(
        const core::NodeConfig& config,
        ObserverList observers = {}) const;

    [[nodiscard]]
    std::vector<std::shared_ptr<core::IAIModel>> create_all_enabled(
        const std::vector<core::NodeConfig>& configs,
        const ObserverList& observers = {}) const;
private:
    AdapterRegistry() = default;

    mutable std::mutex mutex_;
    std::unordered_map<std::string, CreatorFn> creators_;
};

template <core::ConfigurableAIModel AdapterT>
class AutoRegister {
public:
    explicit AutoRegister(std::string adapter_type) {
        AdapterRegistry::instance().register_type<AdapterT>(std::move(adapter_type));
    }
};

[[nodiscard]]
AppConfig parse_app_config(const nlohmann::json& j);
[[nodiscard]]
AppConfig load_app_config_from_file(const std::filesystem::path& path);

} // namespace ai_coord::meta

#endif // METAPROGRAMMING_ADAPTER_REGISTRY_HPP