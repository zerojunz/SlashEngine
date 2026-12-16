#pragma once

#include <string>
#include <string_view>

namespace slash::history::detail {

// `folder` and `name` joined with one '/'.
inline std::string join_path(std::string_view folder, std::string_view name) {
    std::string path(folder);
    if (!path.empty() && path.back() != '/' && path.back() != '\\') {
        path += '/';
    }
    path += name;
    return path;
}

} // namespace slash::history::detail
