#ifndef PATTERNS_ROUTING_STRATEGY_HPP
#define PATTERNS_ROUTING_STRATEGY_HPP

#include "concurrency/async_fanout.hpp"
#include "core/concepts.hpp"
#include "core/i_ai_model.hpp"
#include "core/types.hpp"

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <vector>

namespace ai_coord::patterns {

using ModelList = std::vector<std::shared_ptr<core::IAIModel>>;

template <core::ResponseScorer Scorer>
[[nodiscard]] std::optional<core::AIResponse> select_best_response(
    const std::vector<core::AIResponse>& responses,
    Scorer&& scorer) {

    struct ScoredCandidate {
        const core::AIResponse* response;
        double score;
    };

    auto scored_view = responses
        | std::views::filter([](const core::AIResponse& r) {
              return r.status == core::ResponseStatus::Ok;
          })
        | std::views::transform([&scorer](const core::AIResponse& r) {
              return ScoredCandidate{
                  &r,
                  static_cast<double>(std::invoke(scorer, r))
              };
          });

    const auto best_it = std::ranges::max_element(
        scored_view,
        [](const ScoredCandidate& a, const ScoredCandidate& b) {
            return a.score < b.score;
        });

    if (best_it == std::ranges::end(scored_view)) {
        return std::nullopt;
    }

    return *((*best_it).response);
}

class IRoutingStrategy {
public:
    virtual ~IRoutingStrategy() = default;

    [[nodiscard]] virtual std::string name() const = 0;
    [[nodiscard]] virtual core::AIResponse execute(
        const core::AIRequest& request,
        const ModelList& models) = 0;
};

class RoundRobinStrategy final : public IRoutingStrategy {
public:
    [[nodiscard]] std::string name() const override { return "round_robin"; }
    [[nodiscard]] core::AIResponse execute(
        const core::AIRequest& request,
        const ModelList& models) override;

private:
    std::atomic<std::size_t> cursor_{0};
};

class FailoverStrategy final : public IRoutingStrategy {
public:
    [[nodiscard]] std::string name() const override { return "failover"; }
    [[nodiscard]] core::AIResponse execute(
        const core::AIRequest& request,
        const ModelList& models) override;
};

class BroadcastBestStrategy final : public IRoutingStrategy {
public:
    using ScorerFn = std::function<double(const core::AIResponse&)>;

    explicit BroadcastBestStrategy(
        std::shared_ptr<concurrency::AsyncFanOut> fanout,
        ScorerFn scorer = default_scorer());

    [[nodiscard]] std::string name() const override { return "broadcast_best"; }
    [[nodiscard]] core::AIResponse execute(
        const core::AIRequest& request,
        const ModelList& models) override;

    [[nodiscard]] static ScorerFn default_scorer();

private:
    std::shared_ptr<concurrency::AsyncFanOut> fanout_;
    ScorerFn scorer_;
};

} // namespace ai_coord::patterns

#endif // PATTERNS_ROUTING_STRATEGY_HPP