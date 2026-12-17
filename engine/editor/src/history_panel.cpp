// The scene panel's History tab: every change to the project, newest first, colored by who made
// it. It reads with history.status and history.log through the session, as any agent does.
#include "colors.hpp"

#include "slash/core/text.hpp"
#include "slash/editor/editor.hpp"
#include "slash/render/image.hpp"
#include "slash/ui/ui.hpp"
#include "slash/world/components.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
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

bool flag_of(const json::Value& object, std::string_view key) {
    const json::Value* value = object.find(key);
    return value != nullptr && value->is_bool() && value->as_bool();
}

// A snapshot as history.log (with snapshots) and history.show give it, as a row.
SnapshotRow snapshot_of(const json::Value& item) {
    SnapshotRow row;
    row.id = json::string_at(item, "id");
    row.label = json::string_at(item, "label");
    row.time = clock_of(json::string_at(item, "time"));
    row.client = json::string_at(item, "client");
    row.scene = json::string_at(item, "scene");
    if (const json::Value* checkpoint = item.find("checkpoint");
        checkpoint != nullptr && checkpoint->is_object()) {
        row.checkpoint = count_of(*checkpoint, "n");
    }
    row.frame = flag_of(item, "frame");
    row.dropped = flag_of(item, "dropped");
    row.unsaved = flag_of(item, "unsaved");
    row.files = count_of(item, "files");
    return row;
}

// The row's second line: when, by whom or what, and whether the world was unsaved.
std::string detail_of(const SnapshotRow& row) {
    std::string out = row.time;
    std::string kind;
    if (row.dropped) {
        kind = "dropped";
    } else if (row.checkpoint != 0) {
        kind = "checkpoint ";
        kind += std::to_string(row.checkpoint);
    } else {
        kind = row.client;
    }
    if (!kind.empty()) {
        out += " \xC2\xB7 ";
        out += kind;
    }
    if (row.unsaved) {
        out += " \xC2\xB7 unsaved";
    }
    return out;
}

// Where a snapshot's row picture is kept in the session's assets.
std::string picture_path(std::string_view id) {
    std::string out = "made:editor/history/";
    out += id;
    out += ".png";
    return out;
}

// Where the open snapshot's picture is kept, at the size history.show gave it; each selection
// puts it again.
constexpr std::string_view kOpenPicture = "made:editor/history/open.png";

// Entities or files added, removed and changed, from a diff's counts.
std::int64_t total_of(const json::Value* counts) {
    if (counts == nullptr || !counts->is_object()) {
        return 0;
    }
    return count_of(*counts, "added") + count_of(*counts, "removed") + count_of(*counts, "changed");
}

// What the snapshot's row and the details' picture are as high as, in pixels.
constexpr float kPictureHeight = 72.0F;
constexpr float kPictureWidth = 96.0F;
constexpr float kDetailPictureHeight = 192.0F;
// A row's picture is kept at most twice its box's size, for screens of twice the density.
constexpr std::uint32_t kThumbnailWidth = 2 * static_cast<std::uint32_t>(kPictureWidth);
constexpr std::uint32_t kThumbnailHeight = 2 * static_cast<std::uint32_t>(kPictureHeight);

// The picture shrunk to fit kThumbnailWidth by kThumbnailHeight with its aspect kept; a smaller one
// as it is.
render::Image thumbnail_of(const render::Image& image) {
    if (image.width <= kThumbnailWidth && image.height <= kThumbnailHeight) {
        return image;
    }
    // The side that fills its bound sets the scale, in whole pixels, rounded.
    const std::uint64_t across = std::uint64_t{kThumbnailWidth} * image.height;
    const std::uint64_t down = std::uint64_t{kThumbnailHeight} * image.width;
    std::uint64_t width = kThumbnailWidth;
    std::uint64_t height = kThumbnailHeight;
    if (across <= down) {
        height = (across + (image.width / 2)) / image.width;
    } else {
        width = (down + (image.height / 2)) / image.height;
    }
    return render::resize_image(image,
                                static_cast<std::uint32_t>(std::max<std::uint64_t>(width, 1)),
                                static_cast<std::uint32_t>(std::max<std::uint64_t>(height, 1)));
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
    return HistoryDetail{.text = std::move(text),
                         .tone = tone,
                         .placeholder = false,
                         .button = {},
                         .button_text = {},
                         .picture = {}};
}

HistoryDetail button_line(std::string text, std::string button, std::string button_text) {
    return HistoryDetail{.text = std::move(text),
                         .tone = HistoryDetail::Tone::Plain,
                         .placeholder = false,
                         .button = std::move(button),
                         .button_text = std::move(button_text),
                         .picture = {}};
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
        snapshot_rows_.clear();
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
    if (history_snapshots_) {
        read_snapshots(more);
    } else {
        read_changes(more);
    }
    // A read follows a move of the project, so what differs from the open snapshot is asked again
    // (history.diff), and the details change only when its words do.
    if (!more && !history_snapshot_.empty()) {
        const std::string before = snapshot_compare_;
        const bool failed = snapshot_compare_failed_;
        compare_snapshot();
        if (snapshot_compare_ != before || snapshot_compare_failed_ != failed) {
            compose_history_details();
        }
    }
}

void Editor::read_changes(bool more) {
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
    auto& more = ecs.get<world::Widget>(world_.find("history_more_row"));
    more.visible = listed && !history_next_.empty();
    more.tooltip_text = history_snapshots_ ? "Older snapshots" : "Older changes";
    const std::string& note = history_note();
    auto& note_widget = ecs.get<world::Widget>(world_.find("history_note"));
    note_widget.visible = history_shown_ && !note.empty();
    if (history_message_error_ && !history_message_.empty()) {
        note_widget.theme_colors["font_color"] = kErrorColor;
    } else {
        note_widget.theme_colors.erase("font_color");
    }
    ecs.get<world::Button>(world_.find("history_snapshot")).disabled = history_off_;
    for (const char* id : {"history_bar", "history_snapshot_row"}) {
        ecs.get<world::Widget>(world_.find(id)).visible = history_shown_;
    }
    for (const auto& [mode, on] : {std::pair{"history_changes_mode", !history_snapshots_},
                                   std::pair{"history_snapshots_mode", history_snapshots_}}) {
        auto& toggle = ecs.get<world::Button>(world_.find(mode));
        toggle.pressed = on;
        toggle.flat = !on;
    }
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
        if (history_snapshots_) {
            show_snapshot_rows();
        } else {
            show_history_rows();
        }
    }
    // The pictures, one a tick, only while the Snapshots list is up.
    if (history_snapshots_ && !history_off_) {
        fetch_snapshot_picture();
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
        // A change and a snapshot are never open together.
        close_snapshot();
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
    press_history_rows();
    compose_history_details();
}

void Editor::press_history_rows() {
    // Both lists' rows, since selecting one kind closes the other; only the list shown has any.
    auto& ecs = world_.ecs();
    for (std::size_t i = 0; i < history_rows_.size(); ++i) {
        const entt::entity row = world_.find("history_row_" + std::to_string(i));
        if (row != entt::null) {
            auto& button = ecs.get<world::Button>(row);
            button.pressed = history_rows_[i].id == history_selected_;
            button.flat = !button.pressed;
        }
    }
    for (std::size_t i = 0; i < snapshot_rows_.size(); ++i) {
        const entt::entity row = world_.find("history_snap_row_" + std::to_string(i));
        if (row != entt::null) {
            auto& button = ecs.get<world::Button>(row);
            button.pressed = snapshot_rows_[i].id == history_snapshot_;
            button.flat = !button.pressed;
        }
    }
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
    } else if (!history_snapshot_.empty()) {
        const SnapshotRow& snap = snapshot_open_;
        HistoryDetail picture = text_line({});
        if (snapshot_picture_open_) {
            picture.picture = kOpenPicture;
        } else {
            picture.placeholder = true;
        }
        (void)lines.add(std::move(picture));
        lines.add(snap.label);
        lines.add(detail_of(snap), HistoryDetail::Tone::Dim);
        // A dropped world holds no file, only the world.
        std::string held = snap.dropped ? "world only" : counted(snap.files, "file", "files");
        if (!snap.scene.empty()) {
            held += " \xC2\xB7 ";
            held += snap.scene;
        }
        lines.add(std::move(held), HistoryDetail::Tone::Dim);
        lines.add(button_line({}, "history_restore", "Restore"));
        lines.add("Compare with now", HistoryDetail::Tone::Dim);
        if (!snapshot_compare_.empty()) {
            lines.add(snapshot_compare_, snapshot_compare_failed_ ? HistoryDetail::Tone::Error
                                                                  : HistoryDetail::Tone::Plain);
        }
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
    bool used_picture = false;
    bool used_fill = false;
    for (std::size_t i = 0; i < history_details_.size(); ++i) {
        const HistoryDetail& line = history_details_[i];
        const std::string number = std::to_string(i);
        std::vector<entt::entity> parts;
        if (!line.picture.empty()) {
            json::Value picture;
            picture["Picture"]["texture"] = line.picture;
            picture["Picture"]["expand_mode"] = "ignore_size";
            picture["Picture"]["stretch_mode"] = "keep_aspect_centered";
            picture["Widget"]["min_size"] =
                json::Array{0.0, static_cast<double>(kDetailPictureHeight)};
            picture["Widget"]["sizing_horizontal"] = "expand_fill";
            picture["Widget"]["pointer_mode"] = "ignore";
            parts.push_back(make("history_detail_picture", picture));
            used_picture = true;
        } else if (line.placeholder) {
            json::Value fill;
            fill["ColorFill"]["color"] = color_json(kPlaceholderColor);
            fill["Widget"]["min_size"] =
                json::Array{0.0, static_cast<double>(kDetailPictureHeight)};
            fill["Widget"]["sizing_horizontal"] = "expand_fill";
            fill["Widget"]["pointer_mode"] = "ignore";
            parts.push_back(make("history_detail_fill", fill));
            used_fill = true;
        }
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
    for (const auto& [id, kept] : {std::pair{"history_detail_picture", used_picture},
                                   std::pair{"history_detail_fill", used_fill}}) {
        const entt::entity unused = kept ? entt::null : world_.find(id);
        if (unused != entt::null) {
            world_.destroy(unused);
        }
    }
    drop_from("history_detail_", history_details_.size());
    drop_from("history_revert_entry_", history_entry_ids_.size());
    for (const char* id : {"history_revert_change", "history_revert_later", "history_revert_cancel",
                           "history_restore"}) {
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
    // The counts the revert, snapshot or restore moved are taken in, so the next poll finds
    // nothing new, and the read counts as the one the editor's own edit asks for.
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
    if (pressed("history_changes_mode")) {
        show_history_snapshots(false);
        return;
    }
    if (pressed("history_snapshots_mode")) {
        show_history_snapshots(true);
        return;
    }
    if (pressed("history_snapshot")) {
        (void)take_snapshot(world_.ecs().get<world::TextField>(world_.find("history_label")).text);
        return;
    }
    if (pressed("history_restore") && !history_snapshot_.empty()) {
        (void)restore_snapshot(history_snapshot_);
        return;
    }
    // The snapshot rows' clicks, read off the tick's events: there can be hundreds of rows.
    for (const ui::UiEvent& event : ui::events(world_)) {
        constexpr std::string_view kRow = "history_snap_row_";
        if (event.kind != "pressed" || !std::string_view{event.id}.starts_with(kRow)) {
            continue;
        }
        const std::string_view number = std::string_view{event.id}.substr(kRow.size());
        std::size_t index = 0;
        const auto parsed = std::from_chars(number.data(), number.data() + number.size(), index);
        if (parsed.ec == std::errc{} && index < snapshot_rows_.size()) {
            select_snapshot(snapshot_rows_[index].id);
            return;
        }
    }
    for (std::size_t i = 0; !history_snapshots_ && i < history_rows_.size(); ++i) {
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

// ---- Snapshots ----

void Editor::show_history_snapshots(bool shown) {
    // With history off there is no list to pick, and the note keeps saying why.
    if (shown == history_snapshots_ || history_off_) {
        return;
    }
    history_snapshots_ = shown;
    // The other list's rows, made again when the tick shows them, and the log read as it is now.
    history_dirty_ = true;
    history_rows_dirty_ = true;
    history_next_.clear();
    history_note_.clear();
    // The list left is taken down at once, so no control of it waits without a parent.
    set_children(world_.find("history_list"), {});
    drop_snapshot_controls(0);
    drop_from("history_line_", 0);
    drop_from("history_strip_", 0);
    drop_from("history_row_", 0);
}

void Editor::read_snapshots(bool more) {
    ++history_calls_;
    json::Value params;
    params["snapshots"] = true;
    // A refresh asks for as many as are shown, so the pages More added stay.
    const std::size_t limit =
        more ? kHistoryRows : std::min(kMostLogged, std::max(kHistoryRows, snapshot_rows_.size()));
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
    std::vector<SnapshotRow> rows;
    if (more) {
        rows = snapshot_rows_;
    }
    if (const json::Value* items = log.value.find("snapshots");
        items != nullptr && items->is_array()) {
        for (const json::Value& item : items->as_array()) {
            rows.push_back(snapshot_of(item));
        }
    }
    const json::Value* next = log.value.find("next");
    history_next_ = next != nullptr && next->is_string() ? next->as_string() : std::string();
    if (rows != snapshot_rows_) {
        snapshot_rows_ = std::move(rows);
        history_rows_dirty_ = true;
    }
    // The pictures are looked at again from the first row; those known are passed over.
    snapshot_cursor_ = 0;
    if (snapshot_rows_.empty()) {
        history_note_ = "No snapshots yet";
    }
}

void Editor::drop_snapshot_controls(std::size_t from) {
    // A row holds either a picture or a placeholder, and which changes, so the numbers of the
    // ones that exist have gaps: each row is asked for by its own ID.
    for (std::size_t i = from; i < snapshot_made_; ++i) {
        const std::string number = std::to_string(i);
        for (const char* prefix : {"history_snap_line_", "history_snap_row_", "history_snap_pic_",
                                   "history_snap_fill_"}) {
            const entt::entity gone = world_.find(prefix + number);
            if (gone != entt::null) {
                world_.destroy(gone);
            }
        }
    }
    snapshot_made_ = std::min(snapshot_made_, from);
}

void Editor::show_snapshot_rows() {
    std::vector<entt::entity> lines;
    lines.reserve(snapshot_rows_.size());
    for (std::size_t i = 0; i < snapshot_rows_.size(); ++i) {
        const SnapshotRow& snap = snapshot_rows_[i];
        const std::string number = std::to_string(i);

        json::Value button;
        std::string words = snap.label;
        words += '\n';
        words += detail_of(snap);
        button["Button"]["text"] = std::move(words);
        button["Button"]["alignment"] = "left";
        button["Button"]["clip_text"] = true;
        button["Button"]["text_overrun_behavior"] = "trim_ellipsis";
        button["Button"]["flat"] = true;
        button["Widget"]["focus_mode"] = "none";
        button["Widget"]["sizing_horizontal"] = "expand_fill";
        button["Widget"]["tooltip_text"] = snap.label;
        const entt::entity text = make("history_snap_row_" + number, button);
        // The selected snapshot stands out.
        auto& look = world_.ecs().get<world::Button>(text);
        look.pressed = snap.id == history_snapshot_;
        look.flat = !look.pressed;

        json::Value line;
        line["StackBox"] = json::Object{};
        line["Widget"]["sizing_horizontal"] = "expand_fill";
        line["Widget"]["theme_constants"]["separation"] = std::int64_t{4};
        lines.push_back(make("history_snap_line_" + number, line));
    }
    // Rows the list no longer has, then the pictures and placeholders of those it has.
    drop_snapshot_controls(snapshot_rows_.size());
    snapshot_made_ = snapshot_rows_.size();
    for (std::size_t i = 0; i < snapshot_rows_.size(); ++i) {
        show_snapshot_picture(i);
    }
    set_children(world_.find("history_list"), lines);
}

void Editor::show_snapshot_picture(std::size_t row) {
    // Rows still to be made take what is known of their pictures as they are.
    if (history_rows_dirty_ || row >= snapshot_made_) {
        return;
    }
    const SnapshotRow& snap = snapshot_rows_[row];
    const std::string number = std::to_string(row);
    const auto found = snapshot_pictures_.find(snap.id);
    const bool has = found != snapshot_pictures_.end() && found->second;
    entt::entity slot = entt::null;
    if (has) {
        json::Value picture;
        picture["Picture"]["texture"] = picture_path(snap.id);
        picture["Picture"]["expand_mode"] = "ignore_size";
        picture["Picture"]["stretch_mode"] = "keep_aspect_centered";
        picture["Widget"]["min_size"] =
            json::Array{static_cast<double>(kPictureWidth), static_cast<double>(kPictureHeight)};
        picture["Widget"]["pointer_mode"] = "ignore";
        slot = make("history_snap_pic_" + number, picture);
    } else {
        json::Value fill;
        fill["ColorFill"]["color"] = color_json(kPlaceholderColor);
        fill["Widget"]["min_size"] =
            json::Array{static_cast<double>(kPictureWidth), static_cast<double>(kPictureHeight)};
        fill["Widget"]["pointer_mode"] = "ignore";
        slot = make("history_snap_fill_" + number, fill);
    }
    // The other kind of slot this row had.
    const entt::entity other =
        world_.find((has ? "history_snap_fill_" : "history_snap_pic_") + number);
    if (other != entt::null) {
        world_.destroy(other);
    }
    set_children(world_.find("history_snap_line_" + number),
                 {slot, world_.find("history_snap_row_" + number)});
}

void Editor::fetch_snapshot_picture() {
    while (snapshot_cursor_ < snapshot_rows_.size()) {
        const std::size_t row = snapshot_cursor_;
        const std::string id = snapshot_rows_[row].id;
        if (snapshot_pictures_.contains(id)) {
            ++snapshot_cursor_;
            continue;
        }
        if (!snapshot_rows_[row].frame) {
            // Files only, or a dropped world: nothing to ask.
            snapshot_pictures_.emplace(id, false);
            ++snapshot_cursor_;
            continue;
        }
        ++snapshot_cursor_;
        (void)fetch_snapshot(id, nullptr, false);
        show_snapshot_picture(row);
        // One a tick, so a long list never stalls one.
        return;
    }
}

command::Reply Editor::fetch_snapshot(const std::string& id, SnapshotRow* item, bool open) {
    json::Value params;
    params["snapshot"] = id;
    params["frame"] = true;
    command::Reply shown = session_->call("history.show", params);
    if (open) {
        snapshot_picture_open_ = false;
    }
    if (!shown.ok) {
        // Nothing is known: a later read's pass asks again.
        return shown;
    }
    // The picture is kept under the snapshot's own ID, which the reply names when the caller
    // gave a label or a prefix.
    std::string key = id;
    if (item != nullptr) {
        if (const json::Value* about = shown.value.find("snapshot"); about != nullptr) {
            *item = snapshot_of(*about);
            item->files = count_of(shown.value, "file_count");
            key = item->id;
        }
    }
    const auto keep = [&](std::string_view path, render::Image image) {
        const std::size_t size = sizeof(render::Image) + image.pixels.capacity();
        return session_->assets().put<render::Image>(path, std::move(image), size).ok();
    };
    const auto known = snapshot_pictures_.find(key);
    bool kept = known != snapshot_pictures_.end() && known->second;
    // A snapshot with no frame, a frame gone from the store or a PNG that won't decode keeps no
    // picture, and the placeholder shows.
    const json::Value* png = shown.value.find("png");
    if (png != nullptr && png->is_string()) {
        const std::optional<std::string> bytes = base64_decode(png->as_string());
        if (bytes.has_value()) {
            Result<render::Image> image = render::decode_image(*bytes);
            if (image.ok()) {
                // The row's is shrunk to its box, and kept; the open snapshot's is as it came.
                if (!kept) {
                    kept = keep(picture_path(key), thumbnail_of(image.value()));
                }
                if (open) {
                    snapshot_picture_open_ = keep(kOpenPicture, std::move(image).value());
                }
            }
        }
    }
    // Asked once for the list: a snapshot never changes, so what had no picture has none again.
    snapshot_pictures_[key] = kept;
    // The picture itself is not kept in the reply.
    shown.value = json::Value{};
    return shown;
}

void Editor::forget_snapshot_pictures() {
    for (const auto& [id, kept] : snapshot_pictures_) {
        if (kept) {
            (void)session_->assets().drop(picture_path(id));
        }
    }
    snapshot_pictures_.clear();
    (void)session_->assets().drop(kOpenPicture);
    snapshot_picture_open_ = false;
}

const SnapshotRow* Editor::snapshot_row(const std::string& id) const {
    const auto found = std::find_if(snapshot_rows_.begin(), snapshot_rows_.end(),
                                    [&](const SnapshotRow& row) { return row.id == id; });
    return found == snapshot_rows_.end() ? nullptr : &*found;
}

void Editor::compare_snapshot() {
    snapshot_compare_.clear();
    snapshot_compare_failed_ = false;
    if (history_snapshot_.empty()) {
        return;
    }
    json::Value params;
    params["from"] = history_snapshot_;
    const command::Reply diff = session_->call("history.diff", params);
    if (!diff.ok) {
        snapshot_compare_ = "Can't compare: ";
        snapshot_compare_ += diff.message;
        snapshot_compare_failed_ = true;
        return;
    }
    // A dropped world has no files to compare, and a files-only snapshot no world.
    const auto holds = [](const json::Value* side) {
        return side != nullptr && side->is_object() && side->find("missing") == nullptr;
    };
    if (const json::Value* files = diff.value.find("files");
        files != nullptr && files->is_object()) {
        snapshot_compare_ =
            counted(total_of(files->find("counts")), "file differs", "files differ");
    }
    if (const json::Value* world = diff.value.find("world");
        world != nullptr && world->is_object() && holds(world->find("from")) &&
        holds(world->find("to"))) {
        const json::Value* entities = world->find("entities");
        if (!snapshot_compare_.empty()) {
            snapshot_compare_ += ", ";
        }
        snapshot_compare_ += counted(entities != nullptr ? total_of(entities->find("counts")) : 0,
                                     "entity differs", "entities differ");
    }
    if (snapshot_compare_.empty()) {
        snapshot_compare_ = "Nothing to compare with";
    }
}

void Editor::close_snapshot() {
    history_snapshot_.clear();
    snapshot_open_ = SnapshotRow{};
    snapshot_compare_.clear();
    snapshot_compare_failed_ = false;
    snapshot_picture_open_ = false;
}

void Editor::select_snapshot(const std::string& id) {
    history_message_.clear();
    history_message_error_ = false;
    history_conflicts_.clear();
    if (!id.empty() && id == history_snapshot_) {
        // Clicked again: it stays open.
        compose_history_details();
        return;
    }
    close_snapshot();
    if (!id.empty()) {
        // A change and a snapshot are never open together.
        history_selected_.clear();
        history_detail_ = json::Value{};
        history_revert_id_.clear();
        SnapshotRow row;
        if (const SnapshotRow* known = snapshot_row(id); known != nullptr) {
            row = *known;
            // Its picture at the details' size, unless it has none (files only, a dropped world, a
            // frame known lost); the row's comes with it when the list has not got to it yet.
            const auto found = snapshot_pictures_.find(row.id);
            const bool listed = found != snapshot_pictures_.end();
            if (row.frame && (!listed || found->second)) {
                (void)fetch_snapshot(row.id, nullptr, true);
                if (!listed) {
                    show_snapshot_picture(static_cast<std::size_t>(known - snapshot_rows_.data()));
                }
            } else if (!listed) {
                snapshot_pictures_.emplace(row.id, false);
            }
        } else if (const command::Reply shown = fetch_snapshot(id, &row, true); !shown.ok) {
            history_message_ = shown.message;
            history_message_error_ = true;
            row = SnapshotRow{};
        } else if (const SnapshotRow* listed = snapshot_row(row.id); listed != nullptr) {
            // Named by its label or a prefix: its row's picture came with it.
            show_snapshot_picture(static_cast<std::size_t>(listed - snapshot_rows_.data()));
        }
        if (!row.id.empty()) {
            history_snapshot_ = row.id;
            snapshot_open_ = std::move(row);
            compare_snapshot();
            world_.ecs()
                .get<world::ScrollBox>(world_.find("history_details_scroll"))
                .scroll_vertical = 0;
        }
    }
    press_history_rows();
    compose_history_details();
}

command::Reply Editor::take_snapshot(std::string label) {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (!label.empty() && blank(label.back())) {
        label.pop_back();
    }
    const std::size_t first = static_cast<std::size_t>(
        std::find_if_not(label.begin(), label.end(), blank) - label.begin());
    label.erase(0, first);
    history_conflicts_.clear();
    if (label.empty()) {
        history_message_ = "Name the snapshot first";
        history_message_error_ = true;
        compose_history_details();
        return command::Reply::failure(command::code::kInvalidArgument, history_message_);
    }
    json::Value params;
    params["label"] = std::move(label);
    command::Reply reply = run("history.snapshot", params);
    history_message_error_ = !reply.ok;
    if (!reply.ok) {
        history_message_ = reply.message;
        compose_history_details();
        return reply;
    }
    history_message_.clear();
    if (history_shown_) {
        world_.ecs().get<world::TextField>(world_.find("history_label")).text.clear();
        show_history_snapshots(true);
        // The snapshot open before is let go first, so the read compares nothing it won't show.
        close_snapshot();
        // The counts it moved are taken in, and the list is read now, so the new one is in it.
        read_history_now();
        select_snapshot(json::string_at(reply.value, "id"));
    }
    return reply;
}

command::Reply Editor::restore_snapshot(const std::string& id) {
    json::Value params;
    params["snapshot"] = id;
    command::Reply reply = run("history.restore", params);
    history_conflicts_.clear();
    history_message_error_ = !reply.ok;
    if (reply.ok) {
        history_message_ = "Restored ";
        history_message_ += json::string_at(reply.value, "label");
    } else {
        history_message_ = reply.message;
    }
    compose_history_details();
    if (reply.ok) {
        // The read asks what differs from now again, which the restore changed.
        read_history_now();
    }
    return reply;
}

} // namespace slash::editor
