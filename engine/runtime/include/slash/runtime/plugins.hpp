#pragma once

#include "slash/plugin/plugins.hpp"

#include <map>
#include <string>
#include <string_view>

namespace slash::runtime {

std::map<std::string, std::string, std::less<>> load_plugins(plugin::Plugins& plugins,
                                                             std::string_view folder);

}
