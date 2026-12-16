// The scene panel's History tab: every change to the project, newest first, colored by who made
// it. It reads with history.status and history.log through the session, as any agent does.
#include "colors.hpp"

#include "slash/editor/editor.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/components.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::editor {
namespace {

// What a tooltip lists of a change's entities and files.
constexpr std::size_t kTooltipItems = 20;
// The most changes history.log gives at once.
constexpr std::size_t kMostLogged = 200;

// "13:05:27" from "2026-11-22T13:05:27.000Z"; the time as it came when it has another shape.
std::string clock_of(std::string_view time) {
    constexpr std::size_t kClockStart = 11;
    constexpr std::size_t kClockLength = 8;
    if (time.size() >= kClockStart + kClockLength && time[kClockStart - 1] == 'T') {
        time = time.substr(kClockStart, kClockLength);
    }
    return std::string{time};
}

std::string counted(std::int64_t count, std::string_view one, std::string_view many) {
    std::string out = std::to_string(count);
    out += ' ';
    out += count == 1 ? one : many;
    return out;
}

// The row's second line: who, when and how much.
std::string detail_of(const HistoryRow& row) {
    std::string out = row.client;
    out += " \xC2\xB7 ";
    out += row.time;
    out += " \xC2\xB7 ";
    out += counted(row.entries, "entry", "entries");
    if (row.added != 0 || row.removed != 0 || row.changed != 0) {
        out += " \xC2\xB7 +";
        out += std::to_string(row.added);
        out += " \xE2\x88\x92";
        out += std::to_string(row.removed);
        out += " ~";
        out += std::to_string(row.changed);
    }
    if (row.files != 0) {
        out += " \xC2\xB7 ";
        out += counted(row.files, "file", "files");
    }
    return out;
}

// A list of names as a tooltip's paragraph, cut after kTooltipItems.
void add_names(std::string& tip, std::string_view title, const json::Value* names) {
    if (names == nullptr || !names->is_array() || names->as_array().empty()) {
        return;
    }
    if (!tip.empty()) {
        tip += '\n';
    }
    tip += title;
    tip += ':';
    std::size_t shown = 0;
    for (const json::Value& name : names->as_array()) {
        if (shown == kTooltipItems || !name.is_string()) {
            break;
        }
        tip += ' ';
        tip += name.as_string();
        ++shown;
    }
}

std::int64_t count_of(const json::Value& object, std::string_view key) {
    const json::Value* value = object.find(key);
    return value != nullptr && value->is_int() ? value->as_int() : 0;
}

std::size_t size_of(const json::Value& object, std::string_view key) {
    const json::Value* value = object.find(key);
    return value != nullptr && value->is_array() ? value->as_array().size() : 0;
}

} // namespace

Vec4 client_color(std::string_view client) {
    if (client == "editor") {
        return kEditorClient;
    }
    if (client == "outside") {
        return kOutsideClient;
    }
    if (client == "slash-cli") {
        return kCliClient;
    }
    // FNV-1a, 32 bits.
    std::uint32_t hash = 2166136261U;
    for (const char c : client) {
        hash ^= static_cast<std::uint8_t>(c);
        hash *= 16777619U;
    }
    return kClientColors.at(hash % kClientColors.size());
}

void Editor::show_history(bool shown) {
    history_shown_ = shown;
    if (shown) {
        assets_shown_ = false;
        scenes_shown_ = false;
        // The log as it is now, and history asked about again, since it may have been off.
        history_dirty_ = true;
        history_off_ = false;
        history_poll_ = 0;
        history_next_.clear();
        history_note_.clear();
    }
    assets_dirty_ = true;
    sync_assets();
}

void Editor::history_more() {
    if (!history_shown_ || history_off_ || history_next_.empty()) {
        return;
    }
    read_history(true);
    sync_assets();
}

bool Editor::poll_history() {
    history_poll_ = 0;
    ++history_calls_;
    const command::Reply status = session_->call("history.status", json::Object{});
    if (!status.ok) {
        // No recorder, or history is off: say why and ask nothing more until the tab is shown
        // again.
        history_off_ = true;
        history_note_ = status.message;
        history_rows_.clear();
        history_tips_.clear();
        history_next_.clear();
        history_rows_dirty_ = true;
        return false;
    }
    // Entries and snapshots move with what is recorded, changes with a new one and bytes with
    // anything appended, a label too.
    const std::array<std::int64_t, 4> counts{
        count_of(status.value, "entries"), count_of(status.value, "snapshots"),
        count_of(status.value, "changes"), count_of(status.value, "bytes")};
    const bool moved = counts != history_counts_;
    history_counts_ = counts;
    return moved;
}

void Editor::read_history(bool more) {
    ++history_calls_;
    json::Value params;
    // A refresh asks for as many as are shown, so the pages More added stay.
    const std::size_t limit =
        more ? kHistoryRows : std::min(kMostLogged, std::max(kHistoryRows, history_rows_.size()));
    params["limit"] = static_cast<std::int64_t>(limit);
    if (more) {
        params["before"] = history_next_;
    }
    history_dirty_ = false;
    history_edit_waiting_ = false;
    history_revision_ = session_->revision();
    const command::Reply log = session_->call("history.log", params);
    if (!log.ok) {
        history_note_ = log.message;
        return;
    }
    history_note_.clear();
    std::vector<HistoryRow> rows;
    std::vector<std::string> tips;
    if (more) {
        rows = history_rows_;
        tips = history_tips_;
    }
    if (const json::Value* changes = log.value.find("changes");
        changes != nullptr && changes->is_array()) {
        for (const json::Value& change : changes->as_array()) {
            HistoryRow row;
            row.id = json::string_at(change, "id");
            row.client = json::string_at(change, "client");
            row.label = json::string_at(change, "label");
            row.time = clock_of(json::string_at(change, "time"));
            row.entries = count_of(change, "entries");
            row.added = count_of(change, "added");
            row.removed = count_of(change, "removed");
            row.changed = count_of(change, "changed");
            // history.log lists at most 20 files and counts them when there are more.
            row.files = change.find("file_count") != nullptr
                            ? count_of(change, "file_count")
                            : static_cast<std::int64_t>(size_of(change, "files"));
            // The label in full, since the row may cut it.
            std::string tip = row.label;
            add_names(tip, "entities", change.find("entities"));
            add_names(tip, "files", change.find("files"));
            rows.push_back(std::move(row));
            tips.push_back(std::move(tip));
        }
    }
    const json::Value* next = log.value.find("next");
    history_next_ = next != nullptr && next->is_string() ? next->as_string() : std::string();
    if (rows != history_rows_ || tips != history_tips_) {
        history_rows_ = std::move(rows);
        history_tips_ = std::move(tips);
        history_rows_dirty_ = true;
    }
    if (history_rows_.empty()) {
        history_note_ = "No changes yet";
    }
}

void Editor::show_history_rows() {
    auto& ecs = world_.ecs();
    std::vector<entt::entity> lines;
    for (std::size_t i = 0; i < history_rows_.size(); ++i) {
        const HistoryRow& change = history_rows_[i];
        const std::string number = std::to_string(i);

        json::Value strip;
        strip["ColorFill"] = json::Object{};
        strip["Widget"]["min_size"] = json::Array{4.0, 0.0};
        strip["Widget"]["pointer_mode"] = "ignore";
        const entt::entity colored = make("history_strip_" + number, strip);
        ecs.get<world::ColorFill>(colored).color = client_color(change.client);

        json::Value button;
        std::string words = change.label;
        words += '\n';
        words += detail_of(change);
        button["Button"]["text"] = std::move(words);
        button["Button"]["alignment"] = "left";
        button["Button"]["clip_text"] = true;
        button["Button"]["text_overrun_behavior"] = "trim_ellipsis";
        button["Button"]["flat"] = true;
        button["Widget"]["focus_mode"] = "none";
        button["Widget"]["sizing_horizontal"] = "expand_fill";
        button["Widget"]["tooltip_text"] = history_tips_[i];
        const entt::entity text = make("history_row_" + number, button);

        json::Value line;
        line["StackBox"] = json::Object{};
        line["Widget"]["sizing_horizontal"] = "expand_fill";
        line["Widget"]["theme_constants"]["separation"] = std::int64_t{2};
        const entt::entity made = make("history_line_" + number, line);
        set_children(made, {colored, text});
        lines.push_back(made);
    }
    drop_from("history_line_", history_rows_.size());
    drop_from("history_strip_", history_rows_.size());
    drop_from("history_row_", history_rows_.size());
    set_children(world_.find("history_list"), lines);
}

void Editor::sync_history() {
    auto& ecs = world_.ecs();
    if (history_shown_ && !history_off_) {
        if (session_->revision() != history_revision_) {
            history_revision_ = session_->revision();
            // Attached, the revision moves as the agent's game plays, not with a change: the
            // poll brings the agent's changes.
            if (attached_.empty()) {
                history_edit_waiting_ = true;
            }
        }
        if (history_dirty_) {
            // The tab opened, and history may be off: ask its status first.
            (void)poll_history();
            if (!history_off_) {
                read_history(false);
            }
        } else if (history_poll_ >= kHistoryPollTicks) {
            // Another session's change within the poll, and an edit of the editor's that waited.
            const bool moved = poll_history();
            if (!history_off_ && (moved || history_edit_waiting_)) {
                read_history(false);
            }
        } else if (history_edit_waiting_ && history_since_edit_ >= kHistoryPollTicks) {
            // A change of the editor's own shows at once, unless one did within the poll.
            history_since_edit_ = 0;
            read_history(false);
        }
    }
    const bool listed = history_shown_ && !history_off_;
    ecs.get<world::Widget>(world_.find("history_scroll")).visible = listed;
    ecs.get<world::Widget>(world_.find("history_more_row")).visible =
        listed && !history_next_.empty();
    ecs.get<world::Widget>(world_.find("history_note")).visible =
        history_shown_ && !history_note_.empty();
    ecs.get<world::Button>(world_.find("history_snapshot")).disabled = history_off_;
    if (!history_shown_) {
        return;
    }
    ecs.get<world::Label>(world_.find("history_note")).text = history_note_;
    if (history_rows_dirty_) {
        history_rows_dirty_ = false;
        show_history_rows();
    }
}

} // namespace slash::editor
