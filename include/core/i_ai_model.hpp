#ifndef CORE_IAIMODEL_HPP
#define CORE_IAIMODEL_HPP

#include <core/types.hpp>

namespace ai_coord::core {

class IAIModel {
public:
    virtual ~IAIModel() = default;

    [[nodiscard]]
    virtual AIResponse generate(const AIRequest& request) = 0;
    [[nodiscard]]
    virtual ModelMetadata metadata() const = 0;
};

} // namespace ai_coord::core

#endif // CORE_IAIMODEL_HPP