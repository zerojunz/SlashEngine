#include "slash/importer/graph_translate.hpp"

#include <array>
#include <utility>

namespace slash::importer {

namespace {

struct SymbolMapEntry {
    std::string_view from;
    std::string_view to;
};

[[nodiscard]] std::string_view map_shader_node(SourceEngineKind source,
                                               std::string_view node_type) noexcept {
    if (source == SourceEngineKind::Unity) {
        constexpr std::array<SymbolMapEntry, 8> kUnityMap{{
            {"SampleTexture2DNode", "texture_sample"},
            {"MultiplyNode", "mul"},
            {"AddNode", "add"},
            {"LerpNode", "mix"},
            {"FresnelNode", "fresnel"},
            {"NormalUnpackNode", "unpack_normal"},
            {"TimeNode", "time"},
            {"PBRMasterNode", "pbr_output"},
        }};
        for (const auto& e : kUnityMap) {
            if (e.from == node_type) {
                return e.to;
            }
        }
    } else if (source == SourceEngineKind::Unreal) {
        constexpr std::array<SymbolMapEntry, 8> kUnrealMap{{
            {"MaterialExpressionTextureSample", "texture_sample"},
            {"MaterialExpressionMultiply", "mul"},
            {"MaterialExpressionAdd", "add"},
            {"MaterialExpressionLinearInterpolate", "mix"},
            {"MaterialExpressionFresnel", "fresnel"},
            {"MaterialExpressionTime", "time"},
            {"MaterialExpressionConstant3Vector", "const_vec3"},
            {"MaterialAttributesOutput", "pbr_output"},
        }};
        for (const auto& e : kUnrealMap) {
            if (e.from == node_type) {
                return e.to;
            }
        }
    } else {
        constexpr std::array<SymbolMapEntry, 7> kGodotMap{{
            {"VisualShaderNodeTexture", "texture_sample"},
            {"VisualShaderNodeVectorOp", "vec_op"},
            {"VisualShaderNodeMix", "mix"},
            {"VisualShaderNodeFresnel", "fresnel"},
            {"VisualShaderNodeInput", "shader_input"},
            {"VisualShaderNodeColorConstant", "const_vec3"},
            {"VisualShaderNodeOutput", "pbr_output"},
        }};
        for (const auto& e : kGodotMap) {
            if (e.from == node_type) {
                return e.to;
            }
        }
    }
    return {};
}

}

ShaderGraphConversionResult translate_shader_graph(SourceEngineKind source,
                                                   const std::vector<ExternalShaderNode>& nodes) {
    ShaderGraphConversionResult res;
    res.nodes.reserve(nodes.size());
    for (const ExternalShaderNode& n : nodes) {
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

    const SymbolMapEntry* table = kUnityScriptMap.data();
    std::size_t table_size = kUnityScriptMap.size();
    if (source == SourceEngineKind::Unreal) {
        table = kUnrealBlueprintMap.data();
        table_size = kUnrealBlueprintMap.size();
    } else if (source == SourceEngineKind::Godot) {
        table = kGodotScriptMap.data();
        table_size = kGodotScriptMap.size();
    }

    ScriptTranslationResult res;
    std::string text(source_code);

    for (std::size_t i = 0U; i < table_size; ++i) {
        const std::string_view from = table[i].from;
        const std::string_view to = table[i].to;
        std::size_t pos = 0U;
        while ((pos = text.find(from, pos)) != std::string::npos) {
            text.replace(pos, from.size(), to);
            pos += to.size();
            ++res.replaced_symbols;
        }
    }

    std::uint32_t line_no = 1U;
    std::size_t start = 0U;
    while (start <= text.size()) {
        const std::size_t nl = text.find('\n', start);
        const std::string_view line = nl == std::string::npos
                                          ? std::string_view(text).substr(start)
                                          : std::string_view(text).substr(start, nl - start);
        if (line.find("StartCoroutine") != std::string_view::npos ||
            line.find("K2Node_Latent") != std::string_view::npos) {
            res.diagnostics.push_back(TranslationDiagnostic{
                .severity = "warning",
                .line = line_no,
                .source_symbol = "async_latent",
                .message = "latent coroutine call requires manual async task review",
            });
        }
        if (nl == std::string::npos) {
            break;
        }
        start = nl + 1U;
        ++line_no;
    }

    res.translated_source = std::move(text);
    return res;
}

}
