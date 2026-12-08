// What the editor keeps while a prompt runs (prompt.cpp), apart from editor.hpp so that its
// users need none of it.
#pragma once

#include "slash/ai/provider.hpp"
#include "slash/editor/editor.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace slash::editor {

// A prompt as it runs.
struct Editor::Prompting {
    std::shared_ptr<ai::Provider> provider;
    std::string model;
    std::vector<ai::ToolSpec> tools;
    // The conversation so far, without the system message, which each round makes anew.
    std::vector<ai::Message> messages;
    std::unique_ptr<ai::Call> call;
    bool running = false;
    bool waiting_for_view = false;
    ai::Message asked; // the person's message, until it is sent
    int rounds = 0;
    std::uint64_t steps_before = 0;   // the session's recorded steps when the prompt began
    std::uint64_t history_before = 0; // and its history changes
    int view_frames = 0;              // frames waited for the view
    std::string label;
};

} // namespace slash::editor
