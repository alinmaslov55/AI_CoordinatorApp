#ifndef METAPROGRAMING_MONITORING_PROXY_HPP
#define METAPROGRAMING_MONITORING_PROXY_HPP

#include "core/concepts.hpp"
#include "core/i_ai_model.hpp"
#include "patterns/observer.hpp"

#include <chrono>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace ai_coord::meta {

template <typename R>
struct InvocationResult {
    R value{};
    std::int64_t duration_ms{0};
    bool threw{false};
    std::string exception_message;
};

template <typename Callable, typename... Args>
    requires std::invocable<Callable, Args...>
auto invoke_monitored(Callable&& fn, Args&&... args){
    using ReturnT = std::remove_cvref_t<std::invoke_result_t<Callable, Args...>>;
    static_assert(!std::is_void_v<ReturnT>, "invoke_monitored expects a non-void return type");

    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();


    InvocationResult<ReturnT> result;
    try {
        result.value = std::invoke(std::forward<Callable>(fn), std::forward<Args>(args)...);
    } catch (const std::exception& ex) {
        result.threw = true;
        result.exception_message = ex.what();
    } catch (...) {
        result.threw = true;
        result.exception_message = "Unknown non-std exception";
    }

    result.duration_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        Clock::now() - start).count();
    return result;
}

template <core::AIModelLike ModelT>
class MonitoringProxy final: public core::IAIModel {
public:
    using ObserverList = std::vector<std::shared_ptr<patterns::IMetricsObserver>>;

    explicit MonitoringProxy(
        std::unique_ptr<ModelT> target,
        ObserverList observers = {}):
        target_(std::move(target)),
        observers_(std::move(observers))
    {
        if (!target_) {
            throw std::invalid_argument("MonitoringProxy target must not be null");
        }
    }

    [[nodiscard]]
    core::AIResponse generate(const core::AIRequest& request) override {
        const core::ModelMetadata meta = target_->metadata();

        auto invoked = invoke_monitored([&]() {
            return target_->generate(request);
        });
        core::AIResponse response;

        if (invoked.threw) {
            response.request_id = request.request_id;
            response.status = core::ResponseStatus::Error;
            response.model_used = meta.name;
            response.latency_ms = invoked.duration_ms;
            response.error = "Unhandled adapter exception: " + invoked.exception_message;
        } else {
            response = std::move(invoked.value);
            if (response.request_id.empty()) {
                response.request_id = request.request_id;
            }
            if (response.model_used.empty()) {
                response.model_used = meta.name;
            }
            response.latency_ms = invoked.duration_ms;
        }

        const patterns::CallEvent event{
            .model_name = meta.name,
            .adapter_type = meta.adapter_type,
            .request_id = response.request_id,
            .status = response.status,
            .latency_ms = response.latency_ms,
            .quality_score = response.quality_score,
            .error = response.error
        };

        for (const auto& observer : observers_) {
            if (observer) {
                observer->on_call_completed(event);
            }
        }

        return response;
    }

    [[nodiscard]] core::ModelMetadata metadata() const override {
        return target_->metadata();
    }

    [[nodiscard]] const ModelT& underlying() const noexcept {
        return *target_;
    }

private:
    std::unique_ptr<ModelT> target_;
    ObserverList observers_;
};

} // namespace ai_coord::meta

#endif // METAPROGRAMING_MONITORING_PROXY_HPP
