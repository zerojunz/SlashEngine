#pragma once

#include "slash/core/json.hpp"

#include <optional>
#include <string>

namespace slash::exporter {

struct ExportOptions {
    std::string target;
    std::string project = ".";
    std::string output;
    std::string engine;
    std::string template_dir;
    bool debug = false;
    bool test = false;
    bool archive_symbols = false;
    std::string library;
};

struct ExportResult {
    bool ok = false;
    json::Value json;
};

[[nodiscard]] ExportResult export_game(const ExportOptions& options);

[[nodiscard]] std::optional<std::string> find_engine(const std::string& engine = {});

}
