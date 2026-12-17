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

// A change as history.log and history.show give it, as a row.
HistoryRow row_of(const json::Value& change) {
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
    return row;
}

// The details never hold more than this many lines, a file's diff more than kDiffLines, or a
// value more than kValueChars characters.
constexpr std::size_t kDetailLines = 200;
constexpr std::size_t kDiffLines = 40;
constexpr std::size_t kValueChars = 120;
// A blocked revert lists this many conflicts, and this many later entries of each.
constexpr std::size_t kMostConflicts = 20;
constexpr std::size_t kMostLater = 3;

constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
constexpr std::string_view kArrow = "\xE2\x86\x92";
constexpr std::string_view kMinus = "\xE2\x88\x92";

// The text cut to at most `most` characters (not bytes), ending in an ellipsis when it was cut.
std::string cut_chars(std::string text, std::size_t most) {
    std::size_t chars = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        // Continuation bytes belong to the character before.
        if ((static_cast<std::uint8_t>(text[i]) & 0xC0U) == 0x80U) {
            continue;
        }
        if (chars == most) {
            text.resize(i);
            text += kEllipsis;
            break;
        }
        ++chars;
    }
    return text;
}

std::string value_text(const json::Value& value) {
    return cut_chars(json::write(value, json::Style::Compact), kValueChars);
}

// "<n> more lines", for the lines a cap left out.
std::string more_lines(std::size_t left) {
    std::string out{kEllipsis};
    out += ' ';
    out += counted(static_cast<std::int64_t>(left), "more line", "more lines");
    return out;
}

// A line of text, and one that is a button alone or has a button after its text.
HistoryDetail text_line(std::string text, HistoryDetail::Tone tone = HistoryDetail::Tone::Plain) {
    return HistoryDetail{.text = std::move(text), .tone = tone, .button = {}, .button_text = {}};
}

HistoryDetail button_line(std::string text, std::string button, std::string button_text) {
    return HistoryDetail{.text = std::move(text),
                         .tone = HistoryDetail::Tone::Plain,
                         .button = std::move(button),
                         .button_text = std::move(button_text)};
}

// The lines of the details, up to kDetailLines of them counting the one that says how many more
// there were.
class Lines {
public:
    // Whether the line was kept; once one isn't, none after it is.
    bool add(HistoryDetail line) {
        if (lines_.size() + 1 < kDetailLines) {
            lines_.push_back(std::move(line));
            return true;
        }
        ++left_;
        return false;
    }
    void add(std::string text, HistoryDetail::Tone tone = HistoryDetail::Tone::Plain) {
        (void)add(text_line(std::move(text), tone));
    }
    std::vector<HistoryDetail> finish() {
        if (left_ > 0) {
            lines_.push_back(text_line(more_lines(left_), HistoryDetail::Tone::Dim));
            left_ = 0;
        }
        return std::move(lines_);
    }

private:
    std::vector<HistoryDetail> lines_;
    std::size_t left_ = 0;
};

// A conflict as one line: its kind and where it is.
std::string conflict_text(const json::Value& conflict) {
    std::string where = json::string_at(conflict, "path");
    if (where.empty()) {
        where = json::string_at(conflict, "id");
        const std::string component = json::string_at(conflict, "component");
        if (!component.empty()) {
            if (!where.empty()) {
                where += ' ';
            }
            where += component;
            where += json::string_at(conflict, "pointer");
        }
    }
    if (where.empty()) {
        where = json::string_at(conflict, "scene");
    }
    if (where.empty()) {
        where = "(unsaved world)";
    }
    std::string out = json::string_at(conflict, "kind");
    out += ": ";
    out += where;
    return cut_chars(std::move(out), kValueChars);
}

// A file's line: its path and how much changed, then the first lines of its diff.
void add_file(Lines& lines, const std::string& path, const json::Value& info) {
    const std::string diff = json::string_at(info, "diff");
    if (diff == "binary" || diff == "too_large" || diff == "missing" || diff.empty()) {
        std::string line = path;
        line += ' ';
        line += diff.empty() ? "changed" : diff;
        lines.add(std::move(line));
        return;
    }
    // Every line of the diff, except the two that name its sides, is counted; the first
    // kDiffLines are shown.
    std::vector<HistoryDetail> shown;
    std::size_t plus = 0;
    std::size_t minus = 0;
    std::size_t total = 0;
    std::size_t number = 0;
    std::string_view rest = diff;
    while (!rest.empty()) {
        const std::size_t end = rest.find('\n');
        const std::string_view line = rest.substr(0, end);
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        ++number;
        if (number <= 2 && (line.starts_with("--- ") || line.starts_with("+++ "))) {
            continue;
        }
        HistoryDetail::Tone tone = HistoryDetail::Tone::Plain;
        if (line.starts_with('+')) {
            ++plus;
            tone = HistoryDetail::Tone::Added;
        } else if (line.starts_with('-')) {
            ++minus;
            tone = HistoryDetail::Tone::Removed;
        } else if (line.starts_with("@@")) {
            tone = HistoryDetail::Tone::Dim;
        }
        if (total < kDiffLines) {
            shown.push_back(text_line(cut_chars(std::string{line}, kValueChars), tone));
        }
        ++total;
    }
    std::string head = path;
    head += " +";
    head += std::to_string(plus);
    head += ' ';
    head += kMinus;
    head += std::to_string(minus);
    lines.add(std::move(head));
    for (HistoryDetail& line : shown) {
        lines.add(std::move(line));
    }
    if (total > kDiffLines) {
        lines.add(more_lines(total - kDiffLines), HistoryDetail::Tone::Dim);
    }
}

// An entry's world changes: each field's before and after, and the entities added and removed.
void add_world(Lines& lines, const json::Value& world) {
    if (const json::Value* changed = world.find("changed");
        changed != nullptr && changed->is_object()) {
        for (const auto& [entity, components] : changed->as_object()) {
            if (!components.is_object()) {
                continue;
            }
            for (const auto& [component, pointers] : components.as_object()) {
                if (!pointers.is_object()) {
                    std::string line = entity;
                    line += ' ';
                    line += component;
                    line += ": ";
                    line += value_text(pointers);
                    lines.add(std::move(line));
                    continue;
                }
                // A missing side of a field is its default, left out of the scene; a missing
                // side of a whole component, or of an entity key such as extends, wasn't there.
                const bool whole = component == "$entity";
                for (const auto& [pointer, pair] : pointers.as_object()) {
                    const char* missing = whole || pointer.empty() ? "(none)" : "(default)";
                    std::string line = entity;
                    line += ' ';
                    line += component;
                    line += pointer;
                    line += ": ";
                    const json::Value* before = pair.find("before");
                    const json::Value* after = pair.find("after");
                    line += before != nullptr ? value_text(*before) : missing;
                    line += ' ';
                    line += kArrow;
                    line += ' ';
                    line += after != nullptr ? value_text(*after) : missing;
                    lines.add(std::move(line));
                }
            }
        }
    }
    for (const auto& [key, tone] : {std::pair{"added", HistoryDetail::Tone::Added},
                                    std::pair{"removed", HistoryDetail::Tone::Removed}}) {
        const json::Value* entities = world.find(key);
        if (entities == nullptr || !entities->is_object()) {
            continue;
        }
        for (const auto& [entity, whole] : entities->as_object()) {
            (void)whole;
            std::string line = key;
            line += ' ';
            line += entity;
            lines.add(std::move(line), tone);
        }
    }
}

// The color a line of the details has.
Vec4 tone_color(HistoryDetail::Tone tone) {
    switch (tone) {
    case HistoryDetail::Tone::Dim:
        return kDimColor;
    case HistoryDetail::Tone::Added:
        return kAddedColor;
    case HistoryDetail::Tone::Removed:
        return kRemovedColor;
    case HistoryDetail::Tone::Error:
        return kErrorColor;
    case HistoryDetail::Tone::Plain:
        break;
    }
    return kNoteColor;
}

json::Value color_json(const Vec4& color) {
    return json::Array{static_cast<double>(color.x), static_cast<double>(color.y),
                       static_cast<double>(color.z), static_cast<double>(color.w)};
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
        history_message_.clear();
        history_message_error_ = false;
        // The details may have been made while another tab was shown.
        history_details_dirty_ = true;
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
        history_message_.clear();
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
        history_message_.clear();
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
            HistoryRow row = row_of(change);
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
        // The selected change stands out.
        auto& look = ecs.get<world::Button>(text);
        look.pressed = change.id == history_selected_;
        look.flat = !look.pressed;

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
    const std::string& note = history_note();
    auto& note_widget = ecs.get<world::Widget>(world_.find("history_note"));
    note_widget.visible = history_shown_ && !note.empty();
    if (history_message_error_ && !history_message_.empty()) {
        note_widget.theme_colors["font_color"] = kErrorColor;
    } else {
        note_widget.theme_colors.erase("font_color");
    }
    ecs.get<world::Button>(world_.find("history_snapshot")).disabled = history_off_;
    // The details take the inspector's place while the tab is shown.
    for (const char* id : {"inspector_title", "inspector_scroll"}) {
        ecs.get<world::Widget>(world_.find(id)).visible = !history_shown_;
    }
    ecs.get<world::Widget>(world_.find("history_details_scroll")).visible = history_shown_;
    if (history_shown_) {
        ecs.get<world::Widget>(world_.find("inspector_actions")).visible = false;
        ecs.get<world::Widget>(world_.find("add_component")).visible = false;
        history_inspector_hidden_ = true;
    } else if (history_inspector_hidden_) {
        // The next tick shows the selection's inspector again.
        history_inspector_hidden_ = false;
        inspector_revision_ = ~std::uint64_t{0};
    }
    if (!history_shown_) {
        return;
    }
    ecs.get<world::Label>(world_.find("history_note")).text = note;
    if (history_rows_dirty_) {
        history_rows_dirty_ = false;
        show_history_rows();
    }
    if (history_details_dirty_) {
        show_history_details();
    }
}

void Editor::select_history(std::string id) {
    history_message_.clear();
    history_message_error_ = false;
    history_conflicts_.clear();
    if (!id.empty() && id == history_selected_ && history_detail_.is_object()) {
        // Clicked again: it stays open.
        compose_history_details();
        return;
    }
    history_selected_.clear();
    history_detail_ = json::Value{};
    if (!id.empty()) {
        json::Value params;
        params["id"] = id;
        command::Reply shown = session_->call("history.show", params);
        if (shown.ok) {
            history_selected_ = std::move(id);
            history_detail_ = std::move(shown.value);
            world_.ecs()
                .get<world::ScrollBox>(world_.find("history_details_scroll"))
                .scroll_vertical = 0;
        } else {
            history_message_ = shown.message;
            history_message_error_ = true;
        }
    }
    // The rows' look, without making them again.
    for (std::size_t i = 0; i < history_rows_.size(); ++i) {
        const entt::entity row = world_.find("history_row_" + std::to_string(i));
        if (row != entt::null) {
            auto& button = world_.ecs().get<world::Button>(row);
            button.pressed = history_rows_[i].id == history_selected_;
            button.flat = !button.pressed;
        }
    }
    compose_history_details();
}

std::vector<std::string> Editor::history_detail_lines() const {
    std::vector<std::string> out;
    for (const HistoryDetail& line : history_details_) {
        if (!line.text.empty()) {
            out.push_back(line.text);
        }
    }
    return out;
}

void Editor::compose_history_details() {
    history_details_dirty_ = true;
    history_entry_ids_.clear();
    Lines lines;
    if (!history_conflicts_.empty()) {
        lines.add("Blocked by", HistoryDetail::Tone::Error);
        bool later_any = false;
        std::size_t listed = 0;
        for (const json::Value& conflict : history_conflicts_) {
            const json::Value* later = conflict.find("later");
            const bool has_later =
                later != nullptr && later->is_array() && !later->as_array().empty();
            later_any = later_any || has_later;
            if (listed == kMostConflicts) {
                continue;
            }
            ++listed;
            lines.add(conflict_text(conflict));
            if (!has_later) {
                continue;
            }
            std::size_t shown = 0;
            for (const json::Value& entry : later->as_array()) {
                if (shown++ == kMostLater) {
                    break;
                }
                std::string text = "  later: ";
                text += json::string_at(entry, "client");
                text += " \xC2\xB7 ";
                text += json::string_at(entry, "label");
                lines.add(cut_chars(std::move(text), kValueChars), HistoryDetail::Tone::Dim);
            }
        }
        if (listed < history_conflicts_.size()) {
            std::string more{kEllipsis};
            more += ' ';
            more += std::to_string(history_conflicts_.size() - listed);
            more += " more";
            lines.add(std::move(more), HistoryDetail::Tone::Dim);
        }
        if (later_any) {
            lines.add(button_line({}, "history_revert_later", "Revert those too"));
        }
        lines.add(button_line({}, "history_revert_cancel", "Cancel"));
    } else if (history_detail_.is_object()) {
        const json::Value* change = history_detail_.find("change");
        const HistoryRow row = change != nullptr ? row_of(*change) : HistoryRow{};
        lines.add(row.label);
        lines.add(detail_of(row), HistoryDetail::Tone::Dim);
        lines.add(button_line({}, "history_revert_change", "Revert change"));
        const json::Value* entries = history_detail_.find("entries");
        if (entries != nullptr && entries->is_array()) {
            for (const json::Value& entry : entries->as_array()) {
                // An entry's Revert is made only when its line fits under the cap, so the
                // buttons are numbered 0 to n - 1 with n the IDs kept.
                const std::size_t number = history_entry_ids_.size();
                std::string head = json::string_at(entry, "command");
                head += " \xC2\xB7 ";
                head += clock_of(json::string_at(entry, "time"));
                if (lines.add(button_line(std::move(head),
                                          "history_revert_entry_" + std::to_string(number),
                                          "Revert"))) {
                    history_entry_ids_.push_back(json::string_at(entry, "id"));
                }
                if (const json::Value* world = entry.find("world");
                    world != nullptr && world->is_object()) {
                    add_world(lines, *world);
                }
                if (const json::Value* files = entry.find("files");
                    files != nullptr && files->is_object()) {
                    for (const auto& [path, info] : files->as_object()) {
                        add_file(lines, path, info);
                    }
                }
            }
        }
    }
    history_details_ = lines.finish();
}

void Editor::show_history_details() {
    history_details_dirty_ = false;
    auto& ecs = world_.ecs();
    std::vector<entt::entity> rows;
    std::vector<std::string_view> used;
    for (std::size_t i = 0; i < history_details_.size(); ++i) {
        const HistoryDetail& line = history_details_[i];
        const std::string number = std::to_string(i);
        std::vector<entt::entity> parts;
        if (!line.text.empty()) {
            json::Value label;
            label["Label"]["text"] = line.text;
            label["Label"]["clip_text"] = true;
            label["Label"]["overflow"] = "trim_ellipsis";
            label["Widget"]["sizing_horizontal"] = "expand_fill";
            label["Widget"]["theme_colors"]["font_color"] = color_json(tone_color(line.tone));
            parts.push_back(make("history_detail_text_" + number, label));
        } else {
            // A row that had text once.
            const entt::entity old = world_.find("history_detail_text_" + number);
            if (old != entt::null) {
                world_.destroy(old);
            }
        }
        if (!line.button.empty()) {
            json::Value button;
            button["Button"]["text"] = line.button_text;
            button["Widget"]["focus_mode"] = "none";
            const entt::entity pressable = make(line.button, button);
            ecs.get<world::Widget>(pressable).visible = true;
            parts.push_back(pressable);
            used.emplace_back(line.button);
        }
        json::Value row;
        row["StackBox"] = json::Object{};
        row["Widget"]["sizing_horizontal"] = "expand_fill";
        row["Widget"]["theme_constants"]["separation"] = std::int64_t{4};
        const entt::entity made = make("history_detail_" + number, row);
        set_children(made, parts);
        rows.push_back(made);
    }
    // Rows and buttons the lines no longer need. The three buttons that stand alone stay, hidden,
    // so they can always be asked about.
    for (std::size_t i = history_details_.size(); i < history_made_; ++i) {
        const entt::entity gone = world_.find("history_detail_text_" + std::to_string(i));
        if (gone != entt::null) {
            world_.destroy(gone);
        }
    }
    history_made_ = history_details_.size();
    drop_from("history_detail_", history_details_.size());
    drop_from("history_revert_entry_", history_entry_ids_.size());
    for (const char* id :
         {"history_revert_change", "history_revert_later", "history_revert_cancel"}) {
        const bool in_use = std::find(used.begin(), used.end(), id) != used.end();
        if (in_use) {
            continue;
        }
        entt::entity idle = world_.find(id);
        if (idle == entt::null) {
            json::Value button;
            button["Button"]["text"] = id;
            button["Widget"]["visible"] = false;
            idle = make(id, button);
        }
        ecs.get<world::Widget>(idle).visible = false;
    }
    set_children(world_.find("history_details"), rows);
}

command::Reply Editor::revert_history(const std::string& id, bool entry, bool include_later) {
    json::Value params;
    params["id"] = id;
    if (entry) {
        params["entry"] = true;
    }
    if (include_later) {
        params["include_later"] = true;
    }
    command::Reply reply = run("history.revert", params);
    history_conflicts_.clear();
    history_message_error_ = !reply.ok;
    if (reply.ok) {
        history_message_ = "Reverted ";
        history_message_ += counted(static_cast<std::int64_t>(size_of(reply.value, "reverted")),
                                    "entry", "entries");
    } else {
        history_message_ = reply.message;
        if (reply.code == command::code::kConflict && reply.data.is_object()) {
            const json::Value* conflicts = reply.data.find("conflicts");
            if (conflicts != nullptr && conflicts->is_array()) {
                history_conflicts_ = conflicts->as_array();
                history_revert_id_ = id;
                history_revert_entry_ = entry;
            }
        }
    }
    compose_history_details();
    if (reply.ok) {
        read_history_now();
    }
    return reply;
}

void Editor::read_history_now() {
    if (!history_shown_ || history_off_) {
        return;
    }
    // The counts the revert moved are taken in, so the next poll finds nothing new, and the read
    // counts as the one the editor's own edit asks for.
    (void)poll_history();
    if (!history_off_) {
        read_history(false);
        history_since_edit_ = 0;
    }
}

void Editor::apply_history_events() {
    if (!history_shown_) {
        return;
    }
    const auto pressed = [&](std::string_view id) {
        const entt::entity control = world_.find(id);
        return control != entt::null && ui::was_pressed(world_, control);
    };
    for (std::size_t i = 0; i < history_rows_.size(); ++i) {
        if (pressed("history_row_" + std::to_string(i))) {
            select_history(history_rows_[i].id);
            return;
        }
    }
    if (pressed("history_revert_change") && !history_selected_.empty()) {
        (void)revert_history(history_selected_, false, false);
        return;
    }
    for (std::size_t i = 0; i < history_entry_ids_.size(); ++i) {
        if (pressed("history_revert_entry_" + std::to_string(i))) {
            (void)revert_history(history_entry_ids_[i], true, false);
            return;
        }
    }
    if (pressed("history_revert_later") && !history_conflicts_.empty()) {
        (void)revert_history(history_revert_id_, history_revert_entry_, true);
        return;
    }
    if (pressed("history_revert_cancel")) {
        history_conflicts_.clear();
        history_message_.clear();
        history_message_error_ = false;
        compose_history_details();
    }
}

} // namespace slash::editor
