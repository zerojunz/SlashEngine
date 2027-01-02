
#include <SPIRV/GlslangToSpv.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <iterator>
#include <map>
#include <spirv_hlsl.hpp>
#include <spirv_msl.hpp>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::size_t kPiece = 8000;

std::uint64_t fnv1a(std::string_view text) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char c : text) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ULL;
    }
    return hash;
}

bool read_file(const std::string& path, std::string& text) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

std::vector<std::uint32_t> compile_glsl(const std::string& path, const std::string& text,
                                        bool d3d12) {
    glslang::TShader shader(EShLangCompute);
    if (d3d12) {
        shader.setPreamble("#define SLASH_D3D12 1\n");
    }
    const char* string = text.c_str();
    const auto length = static_cast<int>(text.size());
    const char* name = path.c_str();
    shader.setStringsWithLengthsAndNames(&string, &length, &name, 1);
    shader.setEnvInput(glslang::EShSourceGlsl, EShLangCompute, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_2);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_5);
    const auto messages =
        // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): glslang's flags combine.
        static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);
    if (!shader.parse(GetDefaultResources(), 460, false, messages)) {
        std::fprintf(stderr, "%s\n", shader.getInfoLog());
        return {};
    }
    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(messages)) {
        std::fprintf(stderr, "%s\n", program.getInfoLog());
        return {};
    }
    std::vector<std::uint32_t> spirv;
    glslang::SpvOptions options;
    options.disableOptimizer = true;
    glslang::GlslangToSpv(*program.getIntermediate(EShLangCompute), spirv, &options);
    return spirv;
}

struct Ids {
    int id = -1;
    int sampler = -1;
};

std::string as_depth(std::string msl, std::string_view name) {
    const std::string type = "texture2d<float> " + std::string(name);
    for (std::size_t at = msl.find(type); at != std::string::npos; at = msl.find(type, at)) {
        msl.replace(at, type.size(), "depth2d<float> " + std::string(name));
    }
    const std::string read = std::string(name) + ".read(";
    for (std::size_t at = msl.find(read); at != std::string::npos;) {
        std::size_t start = at;
        while (start > 0 && (std::isalnum(static_cast<unsigned char>(msl[start - 1])) != 0 ||
                             msl[start - 1] == '_' || msl[start - 1] == '.')) {
            --start;
        }
        std::size_t end = at + read.size();
        for (int depth = 1; end < msl.size() && depth > 0; ++end) {
            if (msl[end] == '(') {
                ++depth;
            } else if (msl[end] == ')') {
                --depth;
            }
        }
        msl.insert(end, ")");
        msl.insert(start, "float4(");
        at = msl.find(read, end + 8);
    }
    return msl;
}

std::string to_msl(const std::vector<std::uint32_t>& spirv, std::map<std::uint32_t, Ids>& ids) {
    spirv_cross::CompilerMSL compiler(spirv);
    auto options = compiler.get_msl_options();
    options.msl_version = spirv_cross::CompilerMSL::Options::make_msl_version(2, 4);
    options.argument_buffers = true;
    options.argument_buffers_tier = spirv_cross::CompilerMSL::Options::ArgumentBuffersTier::Tier2;
    options.platform = spirv_cross::CompilerMSL::Options::macOS;
    compiler.set_msl_options(options);

    struct Resource {
        std::uint32_t binding = 0;
        std::uint32_t count = 1;
        bool sampled = false;
    };
    std::vector<Resource> resources;
    const spirv_cross::ShaderResources all = compiler.get_shader_resources();
    const auto add = [&](const spirv_cross::SmallVector<spirv_cross::Resource>& list,
                         bool sampled) {
        for (const spirv_cross::Resource& resource : list) {
            const spirv_cross::SPIRType& type = compiler.get_type(resource.type_id);
            Resource entry;
            entry.binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
            entry.count = type.array.empty() ? 1 : type.array[0];
            entry.sampled = sampled;
            resources.push_back(entry);
        }
    };
    add(all.uniform_buffers, false);
    add(all.storage_buffers, false);
    add(all.storage_images, false);
    add(all.sampled_images, true);
    add(all.acceleration_structures, false);
    std::sort(resources.begin(), resources.end(),
              [](const Resource& a, const Resource& b) { return a.binding < b.binding; });
    std::uint32_t next = 0;
    for (const Resource& resource : resources) {
        spirv_cross::MSLResourceBinding binding;
        binding.stage = spv::ExecutionModelGLCompute;
        binding.desc_set = 0;
        binding.binding = resource.binding;
        binding.count = resource.count;
        binding.msl_buffer = next;
        binding.msl_texture = next;
        Ids& placed = ids[resource.binding];
        placed.id = static_cast<int>(next);
        next += resource.count;
        if (resource.sampled) {
            binding.msl_sampler = next;
            placed.sampler = static_cast<int>(next);
            next += resource.count;
        }
        compiler.add_msl_resource_binding(binding);
    }
    std::string msl = compiler.compile();
    for (const spirv_cross::Resource& resource : all.sampled_images) {
        if (resource.name.find("depth") != std::string::npos) {
            msl = as_depth(std::move(msl), resource.name);
        }
    }
    return msl;
}

std::string localize_ray_queries(std::string hlsl) {
    const std::string marker = "\nstatic RayQuery<";
    std::size_t search = 0;
    while (true) {
        const std::size_t at = hlsl.find(marker, search);
        if (at == std::string::npos) {
            return hlsl;
        }
        const std::size_t line_end = hlsl.find('\n', at + 1);
        const std::string declaration = hlsl.substr(at + 8, line_end - at - 8);
        const std::size_t space = declaration.rfind(' ');
        const std::string name = declaration.substr(space + 1, declaration.size() - space - 2);
        const auto is_word = [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == '_';
        };
        std::vector<std::size_t> uses;
        for (std::size_t use = hlsl.find(name, line_end); use != std::string::npos;
             use = hlsl.find(name, use + name.size())) {
            const bool before = use > 0 && is_word(hlsl[use - 1]);
            const bool after = use + name.size() < hlsl.size() && is_word(hlsl[use + name.size()]);
            if (!before && !after) {
                uses.push_back(use);
            }
        }
        search = line_end;
        if (uses.empty()) {
            continue;
        }
        const std::size_t open = hlsl.rfind("\n{\n", uses.front());
        const std::size_t close = hlsl.find("\n}\n", uses.front());
        if (open == std::string::npos || close == std::string::npos || open < line_end ||
            uses.back() > close) {
            continue;
        }
        hlsl.insert(open + 3, "    " + declaration + "\n");
        hlsl.erase(at, line_end - at);
        search = at;
    }
}

std::string to_hlsl(const std::vector<std::uint32_t>& spirv, std::map<std::uint32_t, Ids>& slots,
                    std::uint32_t& samplers) {
    spirv_cross::CompilerHLSL compiler(spirv);
    auto options = compiler.get_hlsl_options();
    options.shader_model = 65;
    compiler.set_hlsl_options(options);

    enum class Kind : std::uint8_t { Cbv, Srv, Uav, Unbounded };
    struct Resource {
        std::uint32_t binding = 0;
        std::uint32_t count = 1;
        Kind kind = Kind::Srv;
        bool sampled = false;
    };
    std::vector<Resource> resources;
    const spirv_cross::ShaderResources all = compiler.get_shader_resources();
    const auto add = [&](const spirv_cross::SmallVector<spirv_cross::Resource>& list, Kind kind,
                         bool sampled) {
        for (const spirv_cross::Resource& resource : list) {
            const spirv_cross::SPIRType& type = compiler.get_type(resource.type_id);
            Resource entry;
            entry.binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
            entry.count = type.array.empty() ? 1 : type.array[0];
            entry.kind = kind;
            if (&list == &all.storage_buffers &&
                compiler.get_buffer_block_flags(resource.id).get(spv::DecorationNonWritable)) {
                entry.kind = Kind::Srv;
            }
            if (entry.count == 0) {
                if (entry.kind != Kind::Srv || sampled) {
                    throw spirv_cross::CompilerError("only arrays of read-only buffers may be "
                                                     "unbounded");
                }
                entry.kind = Kind::Unbounded;
            }
            entry.sampled = sampled;
            resources.push_back(entry);
        }
    };
    add(all.uniform_buffers, Kind::Cbv, false);
    add(all.storage_buffers, Kind::Uav, false);
    add(all.storage_images, Kind::Uav, false);
    add(all.sampled_images, Kind::Srv, true);
    add(all.acceleration_structures, Kind::Srv, false);
    std::sort(resources.begin(), resources.end(),
              [](const Resource& a, const Resource& b) { return a.binding < b.binding; });

    std::array<std::uint32_t, 4> counts{};
    for (const Resource& resource : resources) {
        counts.at(static_cast<std::size_t>(resource.kind)) +=
            resource.kind == Kind::Unbounded ? 1 : resource.count;
    }
    if (counts[static_cast<std::size_t>(Kind::Unbounded)] > 1) {
        throw spirv_cross::CompilerError("a shader may have one unbounded array");
    }
    const std::array<std::uint32_t, 4> first{0, counts[0], counts[0] + counts[1],
                                             counts[0] + counts[1] + counts[2]};
    std::array<std::uint32_t, 4> next{};
    samplers = 0;
    for (const Resource& resource : resources) {
        const auto kind = static_cast<std::size_t>(resource.kind);
        spirv_cross::HLSLResourceBinding binding;
        binding.stage = spv::ExecutionModelGLCompute;
        binding.desc_set = 0;
        binding.binding = resource.binding;
        const std::uint32_t reg = resource.kind == Kind::Unbounded ? counts[1] : next.at(kind);
        binding.cbv.register_binding = reg;
        binding.srv.register_binding = reg;
        binding.uav.register_binding = reg;
        Ids& placed = slots[resource.binding];
        placed.id = static_cast<int>(first.at(kind) + next.at(kind));
        next.at(kind) += resource.kind == Kind::Unbounded ? 1 : resource.count;
        if (resource.sampled) {
            binding.sampler.register_binding = samplers;
            placed.sampler = static_cast<int>(samplers);
            samplers += resource.count;
        }
        compiler.add_hlsl_resource_binding(binding);
    }
    std::string hlsl = localize_ray_queries(compiler.compile());

    const std::string volatile_data = ", flags = DESCRIPTORS_VOLATILE | DATA_VOLATILE)";
    std::string table;
    const auto range = [&](const char* type, const char* reg, std::uint32_t at,
                           const std::string& count) {
        table += table.empty() ? "" : ", ";
        table += std::string(type) + "(" + reg + std::to_string(at) +
                 ", numDescriptors = " + count + volatile_data;
    };
    if (counts[0] > 0) {
        range("CBV", "b", 0, std::to_string(counts[0]));
    }
    if (counts[1] > 0) {
        range("SRV", "t", 0, std::to_string(counts[1]));
    }
    if (counts[2] > 0) {
        range("UAV", "u", 0, std::to_string(counts[2]));
    }
    if (counts[3] > 0) {
        range("SRV", "t", counts[1], "unbounded");
    }
    std::string signature = "DescriptorTable(" + table + ")";
    if (samplers > 0) {
        signature += ", DescriptorTable(Sampler(s0, numDescriptors = " + std::to_string(samplers) +
                     ", flags = DESCRIPTORS_VOLATILE))";
    }
    const std::string threads = "[numthreads(";
    const std::size_t at = hlsl.find(threads);
    if (at == std::string::npos) {
        throw spirv_cross::CompilerError("the HLSL has no [numthreads]");
    }
    hlsl.insert(at, "[RootSignature(\"" + signature + "\")]\n");
    return hlsl;
}

std::string pieces(std::string_view text, std::string_view delimiter) {
    std::string out;
    for (std::size_t at = 0; at < text.size(); at += kPiece) {
        if (at > 0) {
            out += ")" + std::string(delimiter) + "\",\n    R\"" + std::string(delimiter) + "(";
        }
        out += text.substr(at, kPiece);
    }
    return out;
}

}

int main(int argc, char** argv) {
    const bool hlsl = argc == 6 && std::string_view(argv[1]) == "--hlsl";
    if (argc != (hlsl ? 6 : 4)) {
        std::fprintf(stderr,
                     "usage: slash-ray-msl <shader.comp> <header> <Name>\n"
                     "       slash-ray-msl --hlsl <shader.comp> <header> <Name> <passes>\n");
        return 2;
    }
    const int first = hlsl ? 2 : 1;
    const std::string source = argv[first];
    const std::string header = argv[first + 1];
    const std::string name = argv[first + 2];
    const std::string passes = hlsl ? argv[first + 3] : "";
    std::string glsl;
    if (!read_file(source, glsl)) {
        std::fprintf(stderr, "can't read %s\n", source.c_str());
        return 1;
    }
    glslang::InitializeProcess();
    const std::vector<std::uint32_t> spirv = compile_glsl(source, glsl, hlsl);
    glslang::FinalizeProcess();
    if (spirv.empty()) {
        return 1;
    }
    std::map<std::uint32_t, Ids> ids;
    std::uint32_t samplers = 0;
    std::string code;
    try {
        code = hlsl ? to_hlsl(spirv, ids, samplers) : to_msl(spirv, ids);
    } catch (const spirv_cross::CompilerError& error) {
        std::fprintf(stderr, "SPIRV-Cross failed for %s: %s\n", source.c_str(), error.what());
        return 1;
    }

    std::uint32_t bindings = 0;
    for (const auto& [binding, placed] : ids) {
        bindings = std::max(bindings, binding + 1);
    }
    std::string table;
    for (std::uint32_t binding = 0; binding < bindings; ++binding) {
        const auto found = ids.find(binding);
        const Ids placed = found != ids.end() ? found->second : Ids{};
        table += "{" + std::to_string(placed.id) + ", " + std::to_string(placed.sampler) + "}";
        table += binding + 1 < bindings ? ", " : "";
    }
    const std::string kind = hlsl ? "Hlsl" : "Msl";
    const std::string delimiter = hlsl ? "hlsl" : "msl";
    std::ostringstream out;
    out << "// clang-format off\n";
    if (hlsl) {
        out << "// profile: cs_6_5\n// passes: " << passes << "\n";
    }
    out << "#pragma once\n\n#include <cstdint>\n\nnamespace slash::render::shaders {\n\n";
    out << "inline constexpr const char* k" << name << kind << "[] = {\n    R\"" << delimiter << "("
        << pieces(code, delimiter) << ")" << delimiter << "\"};\n\n";
    if (hlsl) {
        out << "inline constexpr int k" << name << "HlslSlots[][2] = {" << table
            << "};\n\ninline constexpr std::uint32_t k" << name << "HlslSamplers = " << samplers
            << ";\n\n";
    } else {
        out << "inline constexpr int k" << name << "MslIds[][2] = {" << table << "};\n\n";
    }
    out << "inline constexpr std::uint64_t k" << name << kind << "From = 0x" << std::hex
        << fnv1a(glsl) << std::dec << "ULL;\n\n}\n";
    std::ofstream file(header, std::ios::binary);
    file << out.str();
    if (!file) {
        std::fprintf(stderr, "can't write %s\n", header.c_str());
        return 1;
    }
    return 0;
}
