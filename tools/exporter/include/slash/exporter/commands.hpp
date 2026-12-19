#pragma once

#include "slash/command/command.hpp"

namespace slash::exporter {

void register_export_commands(command::Registry& registry);

void register_api_commands(command::Registry& registry);

}
