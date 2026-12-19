#pragma once

#include <string_view>

namespace slash::command::work {

void remove_checkpoints(std::string_view project_root, std::string_view session);

}
