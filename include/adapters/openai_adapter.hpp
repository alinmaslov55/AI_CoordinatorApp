#ifndef ADAPTERS_OPENAI_HPP
#define ADAPTERS_OPENAI_HPP

#include "core/i_ai_model.hpp"
#include "core/types.hpp"

namespace ai_coord::adapters {

class OpenAIStyleAdapter final : public core::IAIModel {
public:
    explicit OpenAIStyleAdapter(const core::NodeConfig& config);

    [[nodiscard]]
    core::AIResponse generate(const core::AIRequest& request) override;
    [[nodiscard]]
    core::ModelMetadata metadata() const override;
private:
    core::NodeConfig config_;
};

} // namespace ai_coord::adapters

#endif // ADAPTERS_OPENAI_HPP