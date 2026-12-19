#pragma once

#include "slash/command/command.hpp"

namespace slash::importer {

struct ImportCommandOptions {
    bool unpack_builds = true;
};

void register_import_commands(command::Registry& registry, ImportCommandOptions options = {});

}
