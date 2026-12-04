#pragma once

// sprite.sheet and sprite.check: one animation's frames generated with the asset library (each
// from the last), sliced from a sheet or listed, packed into an atlas with its .frames.json, and
// measured for frame-to-frame consistency.

#include "slash/command/session.hpp"
#include "slash/core/result.hpp"

#include <string>
#include <string_view>

namespace slash::library {

// The bytes of the library asset an ID, or the start of one, names: the machine's library's, or
// the team's.
[[nodiscard]] Result<std::string> asset_bytes(command::Session& session, std::string_view id);

void register_sprite_commands(command::Registry& registry);

} // namespace slash::library
