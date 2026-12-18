#include "staging.hpp"

#include <utility>

namespace slash::command {

Result<bool> stage_with_undo(Session& session, const std::string& file, std::string bytes) {
    auto before = session.read_project_file(file);
    if (!before) {
        return before.error();
    }
    if (before.value() == bytes) {
        return false;
    }
    if (auto staged = session.stage_file(file, bytes); !staged) {
        return staged.error();
    }
    session.add_undo_file(file, std::move(before).value(), std::move(bytes));
    return true;
}

} // namespace slash::command
