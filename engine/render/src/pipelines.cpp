#include "slash/render/pipelines.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::render {

namespace {

constexpr std::array<std::string_view, 4> kPasses{"canvas", "mesh", "normal", "motion"};
constexpr std::array<std::string_view, 6> kTargets{"rgba8",   "bgra8",      "rgba16f",
                                                   "rgb10a2", "rgba8_srgb", "bgra8_srgb"};
constexpr std::array<std::string_view, 2> kKinds{"sprite", "material"};
constexpr std::array<std::string_view, 8> kFields{"pass", "target", "shader",  "kind",
                                                  "cull", "blend",  "blended", "clustered"};

void mix(std::uint64_t& hash, std::span<const unsigned char> bytes) {
    for (const unsigned char byte : bytes) {
        hash ^= byte;
        hash *= 0x100000001b3ULL;
    }
}

void mix_words(std::uint64_t& hash, const std::vector<std::uint32_t>& words) {
    for (const std::uint32_t word : words) {
        const std::array<unsigned char, 4> bytes{static_cast<unsigned char>(word & 0xFFU),
                                                 static_cast<unsigned char>((word >> 8U) & 0xFFU),
                                                 static_cast<unsigned char>((word >> 16U) & 0xFFU),
                                                 static_cast<unsigned char>((word >> 24U) & 0xFFU)};
        mix(hash, bytes);
    }
    const std::array<unsigned char, 1> end{0xFF};
    mix(hash, end);
}

void mix_text(std::uint64_t& hash, std::string_view text) {
    mix(hash, {reinterpret_cast<const unsigned char*>(text.data()), text.size()});
    const std::array<unsigned char, 1> end{0xFF};
    mix(hash, end);
}

bool known(std::span<const std::string_view> names, std::string_view name) {
    return std::ranges::find(names, name) != names.end();
}

Error at(const std::string& pointer, std::string message) {
    return make_error(ErrorCode::InvalidArgument, pointer + ": " + std::move(message));
}

}

std::string shader_hash(const CompiledShader& shader) {
    std::uint64_t hash = 0xcbf29ce484222325ULL;
    const std::array<unsigned char, 2> header{
        static_cast<unsigned char>(shader.type),
        static_cast<unsigned char>(shader.compositor_compute)};
    mix(hash, header);
    mix_words(hash, shader.spirv_vertex);
    mix_words(hash, shader.spirv_fragment);
    if (shader.compositor_compute || !shader.spirv_compute.empty() || !shader.msl_compute.empty() ||
        !shader.wgsl_compute.empty()) {
        mix_words(hash, shader.spirv_compute);
        mix_text(hash, shader.msl_compute);
        mix_text(hash, shader.wgsl_compute);
        mix_text(hash, shader.hlsl);
    }
    for (const ShaderStage* stage : {&shader.clustered, &shader.normal_roughness, &shader.motion}) {
        mix_words(hash, stage->spirv);
    }
    static constexpr std::string_view kDigits = "0123456789abcdef";
    std::string out(16, '0');
    for (std::size_t i = 0; i < 16; ++i) {
        out[15 - i] = kDigits[(hash >> (i * 4)) & 0xFU];
    }
    return out;
}

std::string_view cull_mode_name(CullMode mode) {
    switch (mode) {
    case CullMode::Back:
        return "back";
    case CullMode::Front:
        return "front";
    case CullMode::Disabled:
        return "disabled";
    }
    return "back";
}

std::optional<CullMode> parse_cull_mode(std::string_view name) {
    for (const CullMode mode : {CullMode::Back, CullMode::Front, CullMode::Disabled}) {
        if (cull_mode_name(mode) == name) {
            return mode;
        }
    }
    return std::nullopt;
}

json::Value pipelines_document(std::span<const PipelineKey> keys) {
    json::Array list;
    const PipelineKey plain;
    for (const PipelineKey& key : keys) {
        json::Object out{{"pass", key.pass}};
        if (!key.target.empty()) {
            out["target"] = key.target;
        }
        if (!key.shader.empty()) {
            out["shader"] = key.shader;
        }
        if (!key.kind.empty()) {
            out["kind"] = key.kind;
        }
        if (key.cull != plain.cull) {
            out["cull"] = std::string(cull_mode_name(key.cull));
        }
        if (key.blend != plain.blend) {
            out["blend"] = std::string(blend_mode_name(key.blend));
        }
        if (key.blended) {
            out["blended"] = true;
        }
        if (key.clustered) {
            out["clustered"] = true;
        }
        list.emplace_back(std::move(out));
    }
    return json::Object{{"format", 1}, {"pipelines", std::move(list)}};
}

Result<std::vector<PipelineKey>> parse_pipelines(const json::Value& document) {
    if (!document.is_object()) {
        return at("", "a .warmup.json file is an object");
    }
    const json::Value* format = document.find("format");
    if (format == nullptr || !format->is_number() || format->as_double() != 1.0) {
        return at("/format", "the format is 1");
    }
    const json::Value* list = document.find("pipelines");
    if (list == nullptr || !list->is_array()) {
        return at("/pipelines", "an array of pipelines");
    }
    std::vector<PipelineKey> keys;
    for (std::size_t i = 0; i < list->as_array().size(); ++i) {
        const json::Value& item = list->as_array()[i];
        const std::string pointer = "/pipelines/" + std::to_string(i);
        if (!item.is_object()) {
            return at(pointer, "a pipeline is an object");
        }
        for (const auto& [name, value] : item.as_object()) {
            std::string field = pointer;
            field += '/';
            field += name;
            if (!known(kFields, name)) {
                return at(field, "unknown field");
            }
            const bool flag = name == "blended" || name == "clustered";
            if (flag ? !value.is_bool() : !value.is_string()) {
                return at(field, flag ? "a boolean" : "a string");
            }
        }
        PipelineKey key;
        const auto text = [&](std::string_view name) {
            const json::Value* found = item.find(name);
            return found != nullptr ? found->as_string() : std::string();
        };
        key.pass = text("pass");
        if (!known(kPasses, key.pass)) {
            return at(pointer + "/pass", "canvas, mesh, normal or motion");
        }
        key.target = text("target");
        const bool drawn = key.pass == "canvas" || key.pass == "mesh";
        if (drawn ? !known(kTargets, key.target) : !key.target.empty()) {
            return at(pointer + "/target",
                      drawn ? "rgba8, bgra8, rgba16f, rgb10a2, rgba8_srgb or bgra8_srgb"
                            : "the prepasses' targets are their own");
        }
        key.shader = text("shader");
        if (!key.shader.empty() &&
            (key.shader.size() != 16 || !std::ranges::all_of(key.shader, [](char c) {
                 return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
             }))) {
            return at(pointer + "/shader", "a shader_hash: 16 hex digits");
        }
        key.kind = text("kind");
        if (key.pass == "canvas" ? !known(kKinds, key.kind) : !key.kind.empty()) {
            return at(pointer + "/kind", key.pass == "canvas" ? "sprite or material"
                                                              : "only canvas pipelines have one");
        }
        if (const json::Value* cull = item.find("cull"); cull != nullptr) {
            const auto mode = parse_cull_mode(cull->as_string());
            if (!mode) {
                return at(pointer + "/cull", "back, front or disabled");
            }
            key.cull = *mode;
        }
        if (const json::Value* blend = item.find("blend"); blend != nullptr) {
            const auto mode = parse_blend_mode(blend->as_string());
            if (!mode) {
                return at(pointer + "/blend", "mix, add, sub, mul or premul_alpha");
            }
            key.blend = *mode;
        }
        if (const json::Value* blended = item.find("blended"); blended != nullptr) {
            key.blended = blended->as_bool();
        }
        if (const json::Value* clustered = item.find("clustered"); clustered != nullptr) {
            key.clustered = clustered->as_bool();
        }
        keys.push_back(std::move(key));
    }
    return keys;
}

std::vector<PipelineKey> merge_pipelines(std::vector<PipelineKey> keys,
                                         std::span<const PipelineKey> more) {
    for (const PipelineKey& key : more) {
        if (std::ranges::find(keys, key) == keys.end()) {
            keys.push_back(key);
        }
    }
    return keys;
}

}
