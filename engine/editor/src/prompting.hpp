#pragma once

#include "slash/ai/provider.hpp"
#include "slash/editor/editor.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace slash::editor {

struct Editor::Prompting {
    std::shared_ptr<ai::Provider> provider;
    std::string model;
    std::vector<ai::ToolSpec> tools;
    std::vector<ai::Message> messages;
    std::unique_ptr<ai::Call> call;
    bool running = false;
    bool waiting_for_view = false;
    ai::Message asked;
    int rounds = 0;
    std::uint64_t steps_before = 0;
    std::uint64_t history_before = 0;
    int view_frames = 0;
    std::string label;
};

}
