// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/command/command.hpp"
#include "slash/command/session.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace slash::command {

void register_l10n_commands(Registry& registry);

struct ExtractedMessage {
    std::string context;
    std::string message;
    std::string plural;
    std::vector<std::string> where;
};

[[nodiscard]] std::vector<ExtractedMessage> extract_messages(Session& session);

[[nodiscard]] std::string write_pot(std::string_view project_name,
                                    const std::vector<std::string>& files,
                                    const std::vector<ExtractedMessage>& messages);

}
