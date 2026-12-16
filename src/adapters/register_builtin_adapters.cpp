#include "adapters/compact_json_adapter.hpp"
#include "adapters/delimited_text_adapter.hpp"
#include "adapters/openai_adapter.hpp"
#include "metaprogramming/adapter_registry.hpp"

namespace ai_coord::adapters {

namespace {

const meta::AutoRegister<OpenAIStyleAdapter> kRegisterOpenAI{"openai"};
const meta::AutoRegister<DelimitedTextAdapter> kRegisterDelimitedText{"delimited_text"};
const meta::AutoRegister<CompactJsonAdapter> kRegisterCompactJson{"compact_json"};

} // namespace

} // namespace ai_coord::adapters