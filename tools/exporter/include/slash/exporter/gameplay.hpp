#pragma once

#include "slash/core/json.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

struct CompileFix {
    std::string file;
    int line = 0;
    int column = 0;
    int end_line = 0;
    int end_column = 0;
    std::string text;
};

struct CompileNote {
    std::string file;
    int line = 0;
    int column = 0;
    std::string message;
};

struct CompileError {
    std::string file;
    int line = 0;
    int column = 0;
    std::string message;
    std::vector<CompileFix> fix;
    std::vector<CompileNote> notes;
};

inline constexpr std::size_t kMaxNotes = 3;

struct CompileDiagnostics {
    std::vector<CompileError> errors;
    std::vector<CompileError> warnings;
};

struct GameplayBuild {
    bool ok = false;
    std::string step;
    std::string message;
    std::vector<CompileError> errors;
    std::string tail;
    std::string library;
    std::string log;

    [[nodiscard]] json::Value to_json() const;
};

[[nodiscard]] GameplayBuild build_gameplay(const std::string& project,
                                           const std::string& engine = {});

struct GameplayCheck {
    bool ran = false;
    std::string step;
    std::string message;
    std::vector<std::string> checked;
    CompileDiagnostics diagnostics;
    std::string tail;
    std::string log;

    [[nodiscard]] json::Value to_json() const;
};

[[nodiscard]] GameplayCheck check_gameplay(const std::string& project,
                                           const std::string& engine = {});

[[nodiscard]] CompileDiagnostics
read_compile_diagnostics(std::string_view log, const std::string& project, std::size_t limit = 20);

[[nodiscard]] std::vector<CompileError>
read_compile_errors(std::string_view log, const std::string& project, std::size_t limit = 20);

}
