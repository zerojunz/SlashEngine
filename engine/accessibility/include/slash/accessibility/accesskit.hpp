#pragma once


#include "slash/accessibility/accessibility.hpp"

#include <accesskit.h>
#include <cstddef>
#include <optional>
#include <vector>

namespace slash::accessibility {

[[nodiscard]] accesskit_node* make_node(const Node& node);

[[nodiscard]] accesskit_tree_update*
make_update(const Snapshot& snapshot, const std::vector<std::size_t>* nodes, bool tree_info);

[[nodiscard]] std::optional<Request> request_of(const accesskit_action_request& request);

}
