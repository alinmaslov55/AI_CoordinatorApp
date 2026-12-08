#ifndef PATTERNS_OBSERVER_HPP
#define PATTERNS_OBSERVER_HPP

#include"core/types.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ai_coord::patterns {

struct CallEvent {
    std::string model_name;
    std::string adapter_type;
    std::string request_id;
    core::ResponseStatus status{core::ResponseStatus::Error};
    std::int64_t latency_ms{0};
    double quality_score{0.0};
    std::string error;
};

class IMetricsObserver {
public:
    virtual ~IMetricsObserver() = default;
    virtual void on_call_completed(const CallEvent& event) = 0;
};

struct ModelStatsSnapshot {
    std::uint64_t total_calls{0};
    std::uint64_t ok_calls{0};
    std::uint64_t error_calls{0};
    std::uint64_t timeout_calls{0};
    double avg_latency_ms{0.0};
    std::int64_t p95_latency_ms{0};
};

class MetricsCollector final: public IMetricsObserver{
public:
    static constexpr std::size_t kMaxLatencySamples = 4096U;

    void on_call_completed(const CallEvent& event) override;

    [[nodiscard]]
    std::optional<ModelStatsSnapshot> model_stats(const std::string& model_name) const;
    [[nodiscard]]
    ModelStatsSnapshot global_stats() const;
    [[nodiscard]]
    nlohmann::json to_json(std::size_t current_queue_size = 0U) const;
    
    void reset();
private:
    struct Bucket {
        std::uint64_t total_calls{0};
        std::uint64_t ok_calls{0};
        std::uint64_t error_calls{0};
        std::uint64_t timeout_calls{0};
        std::int64_t total_latency_ms{0};
        std::vector<std::int64_t> latencies_ms;
        std::size_t write_cursor{0};

        void record(const CallEvent& event);
        [[nodiscard]] ModelStatsSnapshot snapshot() const;
    };

    mutable std::mutex mutex_;
    Bucket global_;
    std::unordered_map<std::string, Bucket> per_model_;
};

class ConsoleLoggerObserver final: public IMetricsObserver {
public:
    explicit ConsoleLoggerObserver(bool log_successes = true) noexcept;
    void on_call_completed(const CallEvent& event) override;
private:
    bool log_successes_;
    std::mutex io_mutex_;
};

} // namespace ai_coord::patterns

#endif // PATTERNS_OBSERVER_HPP
