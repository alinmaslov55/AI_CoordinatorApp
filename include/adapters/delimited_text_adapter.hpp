#ifndef ADAPTERS_DELIMITEDTEXT_HPP
#define ADAPTERS_DELIMITEDTEXT_HPP

#include "core/i_ai_model.hpp"
#include "core/types.hpp"

namespace ai_coord::adapters {

class DelimitedTextAdapter final : public core::IAIModel {
public:
    explicit DelimitedTextAdapter(const core::NodeConfig& config);

    [[nodiscard]]
    core::AIResponse generate(const core::AIRequest& request) override;
    [[nodiscard]]
    core::ModelMetadata metadata() const override;

private:
    core::NodeConfig config_;
};

} // namespace ai_coord::adapters

#endif // ADAPTERS_DELIMITEDTEXT_HPP