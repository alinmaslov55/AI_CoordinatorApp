#include "patterns/routing_strategy.hpp"

#include <chrono>
#include <stdexcept>
#include <utility>

namespace ai_coord::patterns {

namespace {

core::AIResponse make_error_response(
    const core::AIRequest& request,
    std::string strategy_name,
    core::ResponseStatus status,
    std::string error_msg,
    std::int64_t latency_ms = 0) {

    core::AIResponse res;
    res.request_id = request.request_id;
    res.status = status;
    res.strategy_used = std::move(strategy_name);
    res.latency_ms = latency_ms;
    res.error = std::move(error_msg);
    return res;
}

} // namespace

core::AIResponse RoundRobinStrategy::execute(
    const core::AIRequest& request,
    const ModelList& models) {

    if (models.empty()) {
        return make_error_response(request, name(), core::ResponseStatus::Error, "No AI models available");
    }

    const std::size_t idx = cursor_.fetch_add(1U, std::memory_order_relaxed) % models.size();
    core::AIResponse response = models[idx]->generate(request);
    response.strategy_used = name();
    return response;
}

core::AIResponse FailoverStrategy::execute(
    const core::AIRequest& request,
    const ModelList& models) {

    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();

    if (models.empty()) {
        return make_error_response(request, name(), core::ResponseStatus::Error, "No AI models available");
    }

    bool all_timeouts = true;
    std::string aggregated_errors;

    for (const auto& model : models) {
        if (!model) {
            continue;
        }

        core::AIResponse response = model->generate(request);
        if (response.status == core::ResponseStatus::Ok) {
            response.strategy_used = name();
            response.latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                Clock::now() - start).count();
            return response;
        }

        if (response.status != core::ResponseStatus::Timeout) {
            all_timeouts = false;
        }
        if (!aggregated_errors.empty()) {
            aggregated_errors.append("; ");
        }
        aggregated_errors.append(response.model_used.empty() ? model->metadata().name : response.model_used);
        aggregated_errors.append(": ");
        aggregated_errors.append(response.error.empty() ? core::to_string(response.status) : response.error);
    }

    const auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now() - start).count();
    return make_error_response(
        request,
        name(),
        all_timeouts ? core::ResponseStatus::Timeout : core::ResponseStatus::Error,
        "All models failed (" + aggregated_errors + ")",
        total_ms);
}

BroadcastBestStrategy::BroadcastBestStrategy(
    std::shared_ptr<concurrency::AsyncFanOut> fanout,
    ScorerFn scorer)
    : fanout_(std::move(fanout)),
      scorer_(std::move(scorer)) {
    if (!fanout_) {
        throw std::invalid_argument("BroadcastBestStrategy requires a non-null AsyncFanOut");
    }
    if (!scorer_) {
        scorer_ = default_scorer();
    }
}

BroadcastBestStrategy::ScorerFn BroadcastBestStrategy::default_scorer() {
    return [](const core::AIResponse& r) -> double {
        const double clamped_ms = static_cast<double>(std::max<std::int64_t>(0, r.latency_ms));
        const double latency_penalty = (clamped_ms / 1000.0) * 0.05;
        return r.quality_score - latency_penalty;
    };
}

core::AIResponse BroadcastBestStrategy::execute(
    const core::AIRequest& request,
    const ModelList& models) {

    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();

    if (models.empty()) {
        return make_error_response(request, name(), core::ResponseStatus::Error, "No AI models available");
    }

    const std::vector<core::AIResponse> responses = fanout_->fan_out(
        models,
        [&request](const std::shared_ptr<core::IAIModel>& model) -> core::AIResponse {
            if (!model) {
                core::AIResponse err;
                err.request_id = request.request_id;
                err.status = core::ResponseStatus::Error;
                err.error = "Null model entry";
                return err;
            }
            return model->generate(request);
        });

    const auto total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now() - start).count();

    if (auto best = select_best_response(responses, scorer_); best.has_value()) {
        best->strategy_used = name();
        best->latency_ms = total_ms;
        return *best;
    }

    bool all_timeouts = !responses.empty();
    std::string aggregated_errors;
    for (const auto& res : responses) {
        if (res.status != core::ResponseStatus::Timeout) {
            all_timeouts = false;
        }
        if (!aggregated_errors.empty()) {
            aggregated_errors.append("; ");
        }
        aggregated_errors.append(res.model_used.empty() ? "unknown" : res.model_used);
        aggregated_errors.append(": ");
        aggregated_errors.append(res.error.empty() ? core::to_string(res.status) : res.error);
    }

    return make_error_response(
        request,
        name(),
        all_timeouts ? core::ResponseStatus::Timeout : core::ResponseStatus::Error,
        "Broadcast failed on all models (" + aggregated_errors + ")",
        total_ms);
}

} // namespace ai_coord::patterns