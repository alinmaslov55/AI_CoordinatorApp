#include "patterns/observer.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace ai_coord::patterns {

namespace {

std::int64_t compute_p95(std::vector<std::int64_t> samples) {
    if (samples.empty()) {
        return 0;
    }
    const double raw_rank = std::ceil(0.95 * static_cast<double>(samples.size()));
    std::size_t index = (raw_rank > 1.0) ? static_cast<std::size_t>(raw_rank) - 1U : 0U;
    if (index >= samples.size()) {
        index = samples.size() - 1U;
    }
    std::nth_element(
        samples.begin(),
        samples.begin() + static_cast<std::ptrdiff_t>(index),
        samples.end());
    return samples[index];
}

nlohmann::json snapshot_to_json(const ModelStatsSnapshot& s) {
    return nlohmann::json{
        {"total_calls", s.total_calls},
        {"ok_calls", s.ok_calls},
        {"error_calls", s.error_calls},
        {"timeout_calls", s.timeout_calls},
        {"avg_latency_ms", s.avg_latency_ms},
        {"p95_latency_ms", s.p95_latency_ms}
    };
}

} // namespace

void MetricsCollector::Bucket::record(const CallEvent& event) {
    ++total_calls;
    switch (event.status) {
        case core::ResponseStatus::Ok:
            ++ok_calls;
            break;
        case core::ResponseStatus::Timeout:
            ++timeout_calls;
            break;
        case core::ResponseStatus::Error:
        case core::ResponseStatus::Overloaded:
            ++error_calls;
            break;
    }

    const std::int64_t clamped_latency = std::max<std::int64_t>(0, event.latency_ms);
    total_latency_ms += clamped_latency;

    if (latencies_ms.size() < kMaxLatencySamples) {
        latencies_ms.push_back(clamped_latency);
    } else {
        latencies_ms[write_cursor] = clamped_latency;
        write_cursor = (write_cursor + 1U) % kMaxLatencySamples;
    }
}

ModelStatsSnapshot MetricsCollector::Bucket::snapshot() const {
    ModelStatsSnapshot out;
    out.total_calls = total_calls;
    out.ok_calls = ok_calls;
    out.error_calls = error_calls;
    out.timeout_calls = timeout_calls;
    if (total_calls > 0U) {
        out.avg_latency_ms =
            static_cast<double>(total_latency_ms) / static_cast<double>(total_calls);
    }
    out.p95_latency_ms = compute_p95(latencies_ms);
    return out;
}

void MetricsCollector::on_call_completed(const CallEvent& event){
    std::lock_guard<std::mutex> lock(mutex_);
    global_.record(event);
    per_model_[event.model_name].record(event);
}

std::optional<ModelStatsSnapshot> MetricsCollector::model_stats(const std::string& model_name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = per_model_.find(model_name);
    if (it == per_model_.end()) {
        return std::nullopt;
    }
    return it->second.snapshot();
}

ModelStatsSnapshot MetricsCollector::global_stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return global_.snapshot();
}

nlohmann::json MetricsCollector::to_json(std::size_t current_queue_size) const {
    std::lock_guard<std::mutex> lock(mutex_);
    nlohmann::json models_json = nlohmann::json::object();
    for (const auto& [name, bucket] : per_model_) {
        models_json[name] = snapshot_to_json(bucket.snapshot());
    }

    return nlohmann::json{
        {"queue_size", current_queue_size},
        {"global", snapshot_to_json(global_.snapshot())},
        {"models", std::move(models_json)}
    };
}

void MetricsCollector::reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    global_ = Bucket{};
    per_model_.clear();
}

ConsoleLoggerObserver::ConsoleLoggerObserver(bool log_successes) noexcept
    : log_successes_(log_successes) {}

void ConsoleLoggerObserver::on_call_completed(const CallEvent& event) {
    if (!log_successes_ && event.status == core::ResponseStatus::Ok) {
        return;
    }

    std::lock_guard<std::mutex> lock(io_mutex_);
    std::clog << "[ProxyMonitor] req=" << event.request_id
              << " model=" << event.model_name
              << " (" << event.adapter_type << ")"
              << " status=" << core::to_string(event.status)
              << " latency=" << event.latency_ms << "ms";
    if (!event.error.empty()) {
        std::clog << " error=\"" << event.error << "\"";
    }
    std::clog << '\n';
}

} // namespace ai_coord::patterns