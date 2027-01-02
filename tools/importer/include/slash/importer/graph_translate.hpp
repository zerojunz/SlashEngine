#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::importer {

enum class SourceEngineKind : std::uint8_t { Unity, Unreal, Godot };

struct ExternalShaderNode {
    std::string id;
    std::string type;
    std::vector<std::string> inputs;
};

struct ConvertedShaderNode {
    std::string id;
    std::string slash_op;
    std::vector<std::string> inputs;
};

struct TranslationDiagnostic {
    std::string severity;
    std::uint32_t line = 0U;
    std::string source_symbol;
    std::string message;
};

struct ShaderGraphConversionResult {
    std::vector<ConvertedShaderNode> nodes;
    std::vector<TranslationDiagnostic> diagnostics;
    std::size_t mapped_count = 0U;
    std::size_t fallback_count = 0U;
};

[[nodiscard]] ShaderGraphConversionResult
translate_shader_graph(SourceEngineKind source, const std::vector<ExternalShaderNode>& nodes);

struct ScriptTranslationResult {
    std::string translated_source;
    std::vector<TranslationDiagnostic> diagnostics;
    std::size_t replaced_symbols = 0U;
};

[[nodiscard]] ScriptTranslationResult translate_script_unit(SourceEngineKind source,
                                                            std::string_view source_code);

}
