#ifndef CORE_CONCEPTS_HPP
#define CORE_CONCEPTS_HPP

#include "core/i_ai_model.hpp"

#include <concepts>
#include <type_traits>

namespace ai_coord::core {

template <typename T>
concept AIModelLike = std::derived_from<T, IAIModel>
    && (!std::is_abstract_v<T>);

template <typename T>
concept ConfigurableAIModel = AIModelLike<T> &&
    std::constructible_from<T, const NodeConfig&>;

template <typename T>
concept ResponseScorer = std::invocable<T, const AIResponse&> &&
    std::floating_point<std::invoke_result_t<T, const AIResponse&>>;

} // namespace ai_coord::core

#endif // CORE_CONCEPTS_HPP