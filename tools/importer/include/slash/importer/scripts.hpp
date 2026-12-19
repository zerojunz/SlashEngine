#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::importer {

enum class ScriptSource : std::uint8_t {
    Gdscript,
    GodotCsharp,
    UnityCsharp,
    UnrealCpp,
};

[[nodiscard]] std::string_view engine_name(ScriptSource source);

enum class FieldKind : std::uint8_t {
    Value,
    Entity,
    Entities,
};

struct ScriptField {
    std::string name;
    std::string source_name;
    std::string type;
    std::string init;
    std::string comment;
    std::string doc;
    std::optional<double> min = std::nullopt;
    std::optional<double> max = std::nullopt;
    FieldKind kind = FieldKind::Value;
    bool exported = false;
};

struct ScriptParam {
    std::string name;
    std::string type;
    std::string source;
};

struct ScriptSignal {
    std::string name;
    std::vector<ScriptParam> params;
    std::string declaration;
};

struct ScriptFunction {
    std::string name;
    std::string source_name;
    std::vector<ScriptParam> params;
    std::string returns = "void";
    std::string declaration;
    std::vector<std::string> body;
    int line = 0;
    bool is_static = false;
};

struct ScriptConstant {
    std::string name;
    std::string type;
    std::string value;
    std::string declaration;
};

struct ScriptEnum {
    std::string name;
    std::vector<std::string> values;
    std::string declaration;
};

struct ScriptConnection {
    std::string scene;
    std::string signal;
    std::string from;
    std::string to;
    std::string method;
    std::string argument;
};

struct Script {
    ScriptSource source = ScriptSource::Gdscript;
    std::string path;
    std::string extends;
    std::string class_name;
    std::string doc;
    bool node = true;
    std::string component;
    std::string system;
    std::string ns;
    std::string task;
    std::string autoload;
    std::vector<ScriptConstant> constants;
    std::vector<ScriptEnum> enums;
    std::vector<ScriptField> fields;
    std::vector<ScriptSignal> signals;
    std::vector<ScriptFunction> functions;
    std::vector<ScriptConnection> connections;
    std::vector<std::string> notes;
};

struct GdscriptOptions {
    std::function<std::string(std::string_view)> resource_path;
};

[[nodiscard]] Script read_gdscript(std::string_view path, std::string_view text,
                                   const GdscriptOptions& options = {});

[[nodiscard]] Script read_csharp(std::string_view path, std::string_view text, ScriptSource source);

[[nodiscard]] Script read_unreal_class(std::string_view path, std::string_view header,
                                       std::string_view source, std::string_view class_name);

[[nodiscard]] std::string skeleton(const Script& script);

[[nodiscard]] std::string registration(const std::vector<std::string>& namespaces);

[[nodiscard]] std::string module_source();

[[nodiscard]] bool is_engine_system(std::string_view name);

[[nodiscard]] std::string cpp_identifier(std::string_view name);

[[nodiscard]] std::string pascal_case(std::string_view name);

}
