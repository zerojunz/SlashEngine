#include "slash/importer/graph_translate.hpp"

#include <array>
#include <set>
#include <span>
#include <utility>

namespace slash::importer {

namespace {

struct SymbolMapEntry {
    std::string_view from;
    std::string_view to;
};

[[nodiscard]] bool is_ident_char(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

[[nodiscard]] bool has_valid_boundaries(std::string_view text, std::size_t pos,
                                        std::string_view pattern) noexcept {
    if (pattern.empty()) {
        return false;
    }
    if (is_ident_char(pattern.front()) && pos > 0U && is_ident_char(text[pos - 1U])) {
        return false;
    }
    const std::size_t end = pos + pattern.size();
    if (is_ident_char(pattern.back()) && end < text.size() && is_ident_char(text[end])) {
        return false;
    }
    return true;
}

[[nodiscard]] std::string_view map_shader_node(SourceEngineKind source,
                                               std::string_view node_type) noexcept {
    static constexpr std::array<SymbolMapEntry, 8> kUnityMap{{
        {"SampleTexture2DNode", "texture_sample"},
        {"MultiplyNode", "mul"},
        {"AddNode", "add"},
        {"LerpNode", "mix"},
        {"FresnelNode", "fresnel"},
        {"NormalUnpackNode", "unpack_normal"},
        {"TimeNode", "time"},
        {"PBRMasterNode", "pbr_output"},
    }};
    static constexpr std::array<SymbolMapEntry, 8> kUnrealMap{{
        {"MaterialExpressionTextureSample", "texture_sample"},
        {"MaterialExpressionMultiply", "mul"},
        {"MaterialExpressionAdd", "add"},
        {"MaterialExpressionLinearInterpolate", "mix"},
        {"MaterialExpressionFresnel", "fresnel"},
        {"MaterialExpressionTime", "time"},
        {"MaterialExpressionConstant3Vector", "const_vec3"},
        {"MaterialAttributesOutput", "pbr_output"},
    }};
    static constexpr std::array<SymbolMapEntry, 7> kGodotMap{{
        {"VisualShaderNodeTexture", "texture_sample"},
        {"VisualShaderNodeVectorOp", "vec_op"},
        {"VisualShaderNodeMix", "mix"},
        {"VisualShaderNodeFresnel", "fresnel"},
        {"VisualShaderNodeInput", "shader_input"},
        {"VisualShaderNodeColorConstant", "const_vec3"},
        {"VisualShaderNodeOutput", "pbr_output"},
    }};

    std::span<const SymbolMapEntry> table;
    switch (source) {
    case SourceEngineKind::Unity:
        table = kUnityMap;
        break;
    case SourceEngineKind::Unreal:
        table = kUnrealMap;
        break;
    case SourceEngineKind::Godot:
        table = kGodotMap;
        break;
    }
    for (const auto& e : table) {
        if (e.from == node_type) {
            return e.to;
        }
    }
    return {};
}

}

ShaderGraphConversionResult translate_shader_graph(SourceEngineKind source,
                                                   const std::vector<ExternalShaderNode>& nodes) {
    ShaderGraphConversionResult res;
    res.nodes.reserve(nodes.size());
    std::set<std::string> known_ids;
    for (const ExternalShaderNode& n : nodes) {
        if (n.id.empty()) {
            res.diagnostics.push_back(TranslationDiagnostic{
                .severity = "error",
                .line = 0U,
                .source_symbol = n.id,
                .message = "empty shader node id",
            });
        } else if (!known_ids.insert(n.id).second) {
            res.diagnostics.push_back(TranslationDiagnostic{
                .severity = "error",
                .line = 0U,
                .source_symbol = n.id,
                .message = "duplicate shader node id",
            });
        }
    }
    for (const ExternalShaderNode& n : nodes) {
        for (const std::string& dep : n.inputs) {
            if (!known_ids.contains(dep)) {
                res.diagnostics.push_back(TranslationDiagnostic{
                    .severity = "warning",
                    .line = 0U,
                    .source_symbol = dep,
                    .message = "dangling shader node input reference",
                });
            }
        }
        const std::string_view mapped = map_shader_node(source, n.type);
        ConvertedShaderNode cn;
        cn.id = n.id;
        cn.inputs = n.inputs;
        if (!mapped.empty()) {
            cn.slash_op = std::string(mapped);
            ++res.mapped_count;
        } else {
            cn.slash_op = "passthrough";
            ++res.fallback_count;
            res.diagnostics.push_back(TranslationDiagnostic{
                .severity = "warning",
                .line = 0U,
                .source_symbol = n.type,
                .message = "unmapped shader node converted to passthrough",
            });
        }
        res.nodes.push_back(std::move(cn));
    }
    return res;
}

ScriptTranslationResult translate_script_unit(SourceEngineKind source,
                                              std::string_view source_code) {
    static constexpr std::array<SymbolMapEntry, 5> kUnityScriptMap{{
        {"void Update()", "void on_tick(float dt)"},
        {"void FixedUpdate()", "void on_fixed_tick(float dt)"},
        {"Time.deltaTime", "dt"},
        {"Input.GetAxis", "input.axis"},
        {"Debug.Log", "log.info"},
    }};
    static constexpr std::array<SymbolMapEntry, 5> kUnrealBlueprintMap{{
        {"EventTick", "on_tick"},
        {"EventBeginPlay", "on_start"},
        {"GetActorLocation", "transform.position"},
        {"SetActorLocation", "transform.set_position"},
        {"PrintString", "log.info"},
    }};
    static constexpr std::array<SymbolMapEntry, 5> kGodotScriptMap{{
        {"func _process(delta):", "void on_tick(float dt)"},
        {"func _physics_process(delta):", "void on_fixed_tick(float dt)"},
        {"func _ready():", "void on_start()"},
        {"Input.get_axis", "input.axis"},
        {"print(", "log.info("},
    }};

    std::span<const SymbolMapEntry> table;
    switch (source) {
    case SourceEngineKind::Unity:
        table = kUnityScriptMap;
        break;
    case SourceEngineKind::Unreal:
        table = kUnrealBlueprintMap;
        break;
    case SourceEngineKind::Godot:
        table = kGodotScriptMap;
        break;
    }

    ScriptTranslationResult res;
    std::string text(source_code);

    for (const SymbolMapEntry& entry : table) {
        std::size_t pos = 0U;
        while ((pos = text.find(entry.from, pos)) != std::string::npos) {
            if (!has_valid_boundaries(text, pos, entry.from)) {
                ++pos;
                continue;
            }
            text.replace(pos, entry.from.size(), entry.to);
            pos += entry.to.size();
            ++res.replaced_symbols;
        }
    }

    std::uint32_t line_no = 1U;
    std::size_t start = 0U;
    while (start <= source_code.size()) {
        const std::size_t nl = source_code.find('\n', start);
        const std::string_view line = nl == std::string_view::npos
                                          ? source_code.substr(start)
                                          : source_code.substr(start, nl - start);
        const bool latent =
            (source == SourceEngineKind::Unity &&
             line.find("StartCoroutine") != std::string_view::npos) ||
            (source == SourceEngineKind::Unreal &&
             line.find("K2Node_Latent") != std::string_view::npos) ||
            (source == SourceEngineKind::Godot && line.find("await ") != std::string_view::npos);
        if (latent) {
            res.diagnostics.push_back(TranslationDiagnostic{
                .severity = "warning",
                .line = line_no,
                .source_symbol = "async_latent",
                .message = "latent coroutine call requires manual async task review",
            });
        }
        if (nl == std::string_view::npos) {
            break;
        }
        start = nl + 1U;
        ++line_no;
    }

    res.translated_source = std::move(text);
    return res;
}

}
