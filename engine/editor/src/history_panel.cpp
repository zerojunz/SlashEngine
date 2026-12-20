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

constexpr std::size_t kTooltipItems = 20;
constexpr std::size_t kMostLogged = 200;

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

bool is_teammate(const HistoryRow& row, std::string_view local_machine_id,
                 std::string_view local_machine) {
    const std::size_t slash = row.writer.find('/');
    const std::string_view writer_machine = slash == std::string_view::npos
                                                ? std::string_view{row.writer}
                                                : std::string_view{row.writer}.substr(0, slash);
    if (!local_machine_id.empty() && !writer_machine.empty()) {
        return writer_machine != local_machine_id;
    }
    if (!local_machine.empty() && !row.machine.empty()) {
        return row.machine != local_machine;
    }
    return false;
}

std::string detail_of(const HistoryRow& row, std::string_view local_machine_id = {},
                      std::string_view local_machine = {}) {
    std::string out = row.client;
    if (is_teammate(row, local_machine_id, local_machine)) {
        const std::string_view where =
            !row.machine.empty() ? std::string_view{row.machine}
                                 : std::string_view{row.writer}.substr(0, row.writer.find('/'));
        out += " @ ";
        out += where;
    }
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

HistoryRow row_of(const json::Value& change) {
    HistoryRow row;
    row.id = json::string_at(change, "id");
    row.client = json::string_at(change, "client");
    row.label = json::string_at(change, "label");
    row.time = clock_of(json::string_at(change, "time"));
    row.machine = json::string_at(change, "machine");
    row.writer = json::string_at(change, "writer");
    row.entries = count_of(change, "entries");
    row.added = count_of(change, "added");
    row.removed = count_of(change, "removed");
    row.changed = count_of(change, "changed");
    row.files = change.find("file_count") != nullptr
                    ? count_of(change, "file_count")
                    : static_cast<std::int64_t>(size_of(change, "files"));
    return row;
}

HistoryConflictRow conflict_row_of(const json::Value& item) {
    HistoryConflictRow row;
    row.id = json::string_at(item, "id");
    row.kind = json::string_at(item, "kind");
    row.path = json::string_at(item, "path");
    row.scene = json::string_at(item, "scene");
    row.entity = json::string_at(item, "entity");
    row.component = json::string_at(item, "component");
    row.pointer = json::string_at(item, "pointer");
    row.at = json::string_at(item, "at");
    row.mine_client = json::string_at(item, "mine_client");
    row.theirs_client = json::string_at(item, "theirs_client");
    row.mine_machine = json::string_at(item, "mine_machine");
    row.theirs_machine = json::string_at(item, "theirs_machine");
    if (const json::Value* base = item.find("base"); base != nullptr) {
        row.base = *base;
    }
    if (const json::Value* mine = item.find("mine"); mine != nullptr) {
        row.mine = *mine;
    }
    if (const json::Value* theirs = item.find("theirs"); theirs != nullptr) {
        row.theirs = *theirs;
    }
    return row;
}

std::string short_id_of(std::string_view id) {
    return std::string{id.substr(0, std::min<std::size_t>(id.size(), 8))};
}

std::string party_label(std::string_view side, std::string_view client, std::string_view machine) {
    std::string out{side};
    if (!client.empty() || !machine.empty()) {
        out += " (";
        out += client.empty() ? "unknown" : client;
        if (!machine.empty()) {
            out += " @ ";
            out += machine;
        }
        out += ')';
    }
    return out;
}

std::string conflict_where(const HistoryConflictRow& conflict) {
    std::string out = conflict.path;
    if (!conflict.entity.empty() && !conflict.component.empty()) {
        out += ' ';
        out += conflict.entity;
        out += ' ';
        out += conflict.component;
        out += conflict.pointer;
    } else if (!conflict.pointer.empty()) {
        out += ' ';
        out += conflict.pointer;
    } else if (!conflict.at.empty()) {
        out += ' ';
        out += conflict.at;
    }
    return out;
}

bool conflict_takes_value(std::string_view kind) {
    return kind == "field" || kind == "json" || kind == "text";
}

std::string superseded_text(const json::Value& sup) {
    std::string out = short_id_of(json::string_at(sup, "conflict"));
    out += ": ";
    const std::string winner = json::string_at(sup, "winner_writer");
    const std::string loser = json::string_at(sup, "loser_writer");
    const std::string winner_time = clock_of(json::string_at(sup, "winner_time"));
    out += winner.empty() ? "winner" : winner;
    if (!winner_time.empty()) {
        out += " (";
        out += winner_time;
        out += ')';
    }
    out += " superseded ";
    out += loser.empty() ? "earlier" : loser;
    return out;
}

bool flag_of(const json::Value& object, std::string_view key) {
    const json::Value* value = object.find(key);
    return value != nullptr && value->is_bool() && value->as_bool();
}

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

std::string picture_path(std::string_view id) {
    std::string out = "made:editor/history/";
    out += id;
    out += ".png";
    return out;
}

constexpr std::string_view kOpenPicture = "made:editor/history/open.png";

std::int64_t total_of(const json::Value* counts) {
    if (counts == nullptr || !counts->is_object()) {
        return 0;
    }
    return count_of(*counts, "added") + count_of(*counts, "removed") + count_of(*counts, "changed");
}

constexpr float kPictureHeight = 72.0F;
constexpr float kPictureWidth = 96.0F;
constexpr float kDetailPictureHeight = 192.0F;
constexpr std::uint32_t kThumbnailWidth = 2 * static_cast<std::uint32_t>(kPictureWidth);
constexpr std::uint32_t kThumbnailHeight = 2 * static_cast<std::uint32_t>(kPictureHeight);

render::Image thumbnail_of(const render::Image& image) {
    if (image.width <= kThumbnailWidth && image.height <= kThumbnailHeight) {
        return image;
    }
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

constexpr std::size_t kDetailLines = 200;
constexpr std::size_t kDiffLines = 40;
constexpr std::size_t kValueChars = 120;
constexpr std::size_t kMostConflicts = 20;
constexpr std::size_t kMostLater = 3;

constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
constexpr std::string_view kArrow = "\xE2\x86\x92";
constexpr std::string_view kMinus = "\xE2\x88\x92";

std::string cut_chars(std::string text, std::size_t most) {
    std::size_t chars = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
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

std::string more_lines(std::size_t left) {
    std::string out{kEllipsis};
    out += ' ';
    out += counted(static_cast<std::int64_t>(left), "more line", "more lines");
    return out;
}

HistoryDetail text_line(std::string text, HistoryDetail::Tone tone = HistoryDetail::Tone::Plain) {
    return HistoryDetail{.text = std::move(text),
                         .tone = tone,
                         .placeholder = false,
                         .button = {},
                         .button_text = {},
                         .field = {},
                         .field_placeholder = {},
                         .picture = {}};
}

HistoryDetail button_line(std::string text, std::string button, std::string button_text) {
    return HistoryDetail{.text = std::move(text),
                         .tone = HistoryDetail::Tone::Plain,
                         .placeholder = false,
                         .button = std::move(button),
                         .button_text = std::move(button_text),
                         .field = {},
                         .field_placeholder = {},
                         .picture = {}};
}

HistoryDetail field_line(std::string field, std::string placeholder, std::string button,
                         std::string button_text) {
    return HistoryDetail{.text = {},
                         .tone = HistoryDetail::Tone::Plain,
                         .placeholder = false,
                         .button = std::move(button),
                         .button_text = std::move(button_text),
                         .field = std::move(field),
                         .field_placeholder = std::move(placeholder),
                         .picture = {}};
}

class Lines {
public:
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

void add_file(Lines& lines, const std::string& path, const json::Value& info) {
    const std::string diff = json::string_at(info, "diff");
    if (diff == "binary" || diff == "too_large" || diff == "missing" || diff.empty()) {
        std::string line = path;
        line += ' ';
        line += diff.empty() ? "changed" : diff;
        lines.add(std::move(line));
        return;
    }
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

}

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
        history_dirty_ = true;
        history_off_ = false;
        history_poll_ = 0;
        history_next_.clear();
        history_note_.clear();
        history_message_.clear();
        history_message_error_ = false;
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
        history_off_ = true;
        history_note_ = status.message;
        history_message_.clear();
        history_rows_.clear();
        history_tips_.clear();
        snapshot_rows_.clear();
        shared_conflicts_.clear();
        shared_superseded_.clear();
        history_conflict_id_.clear();
        history_resolve_error_.clear();
        history_open_conflicts_ = 0;
        history_machine_.clear();
        history_machine_id_.clear();
        history_mode_.clear();
        history_next_.clear();
        history_rows_dirty_ = true;
        return false;
    }
    history_machine_ = json::string_at(status.value, "machine");
    history_machine_id_ = json::string_at(status.value, "machine_id");
    history_mode_ = json::string_at(status.value, "mode");
    const std::int64_t open_conflicts = count_of(status.value, "open_conflicts");
    const std::int64_t teammates_waiting = count_of(status.value, "teammates_waiting");
    history_open_conflicts_ = open_conflicts;
    const std::array<std::int64_t, 6> counts{count_of(status.value, "entries"),
                                             count_of(status.value, "snapshots"),
                                             count_of(status.value, "changes"),
                                             count_of(status.value, "bytes"),
                                             teammates_waiting,
                                             open_conflicts};
    const bool moved = counts != history_counts_;
    history_counts_ = counts;
    return moved;
}

void Editor::read_history(bool more) {
    if (history_conflicts_view_) {
        read_conflicts();
    } else if (history_snapshots_) {
        read_snapshots(more);
    } else {
        read_changes(more);
    }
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
        words += detail_of(change, history_machine_id_, history_machine_);
        button["Button"]["text"] = std::move(words);
        button["Button"]["alignment"] = "left";
        button["Button"]["clip_text"] = true;
        button["Button"]["text_overrun_behavior"] = "trim_ellipsis";
        button["Button"]["flat"] = true;
        button["Widget"]["focus_mode"] = "none";
        button["Widget"]["sizing_horizontal"] = "expand_fill";
        button["Widget"]["tooltip_text"] = history_tips_[i];
        const entt::entity text = make("history_row_" + number, button);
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
            if (attached_.empty()) {
                history_edit_waiting_ = true;
            }
        }
        if (history_dirty_) {
            (void)poll_history();
            if (!history_off_) {
                read_history(false);
            }
        } else if (history_poll_ >= kHistoryPollTicks) {
            const bool moved = poll_history();
            if (!history_off_ && (moved || history_edit_waiting_)) {
                read_history(false);
            }
        } else if (history_edit_waiting_ && history_since_edit_ >= kHistoryPollTicks) {
            history_since_edit_ = 0;
            read_history(false);
        }
    }
    const bool listed = history_shown_ && !history_off_;
    ecs.get<world::Widget>(world_.find("history_scroll")).visible = listed;
    auto& more = ecs.get<world::Widget>(world_.find("history_more_row"));
    more.visible = listed && !history_conflicts_view_ && !history_next_.empty();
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
    ecs.get<world::Widget>(world_.find("history_conflicts_mode")).visible =
        history_shown_ &&
        (history_mode_ == "shared" || history_open_conflicts_ > 0 || history_conflicts_view_);
    std::string conflicts_label = "Conflicts";
    if (history_open_conflicts_ > 0) {
        conflicts_label += " (";
        conflicts_label += std::to_string(history_open_conflicts_);
        conflicts_label += ')';
    }
    ecs.get<world::Button>(world_.find("history_conflicts_mode")).text = std::move(conflicts_label);
    for (const auto& [mode, on] :
         {std::pair{"history_changes_mode", !history_snapshots_ && !history_conflicts_view_},
          std::pair{"history_snapshots_mode", history_snapshots_},
          std::pair{"history_conflicts_mode", history_conflicts_view_}}) {
        auto& toggle = ecs.get<world::Button>(world_.find(mode));
        toggle.pressed = on;
        toggle.flat = !on;
        toggle.disabled = history_off_;
    }
    for (const char* id : {"inspector_title", "inspector_scroll"}) {
        ecs.get<world::Widget>(world_.find(id)).visible = !history_shown_;
    }
    ecs.get<world::Widget>(world_.find("history_details_scroll")).visible = history_shown_;
    if (history_shown_) {
        ecs.get<world::Widget>(world_.find("inspector_actions")).visible = false;
        ecs.get<world::Widget>(world_.find("add_component")).visible = false;
        history_inspector_hidden_ = true;
    } else if (history_inspector_hidden_) {
        history_inspector_hidden_ = false;
        inspector_revision_ = ~std::uint64_t{0};
    }
    if (!history_shown_) {
        return;
    }
    ecs.get<world::Label>(world_.find("history_note")).text = note;
    if (history_rows_dirty_) {
        history_rows_dirty_ = false;
        if (history_conflicts_view_) {
            show_conflict_rows();
        } else if (history_snapshots_) {
            show_snapshot_rows();
        } else {
            show_history_rows();
        }
    }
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
    history_resolve_error_.clear();
    if (!id.empty() && id == history_selected_ && history_detail_.is_object()) {
        compose_history_details();
        return;
    }
    history_selected_.clear();
    history_detail_ = json::Value{};
    if (!id.empty()) {
        close_snapshot();
        history_conflict_id_.clear();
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
    for (std::size_t i = 0; i < shared_conflicts_.size(); ++i) {
        const entt::entity row = world_.find("history_conflict_row_" + std::to_string(i));
        if (row != entt::null) {
            auto& button = ecs.get<world::Button>(row);
            button.pressed = shared_conflicts_[i].id == history_conflict_id_;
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
    } else if (!history_conflict_id_.empty()) {
        const auto found = std::find_if(
            shared_conflicts_.begin(), shared_conflicts_.end(),
            [&](const HistoryConflictRow& item) { return item.id == history_conflict_id_; });
        if (found != shared_conflicts_.end()) {
            const HistoryConflictRow& conflict = *found;
            lines.add(conflict.path);
            std::string meta = conflict.kind;
            meta += " \xC2\xB7 ";
            meta += conflict.id;
            const std::string extra = conflict_where(conflict);
            if (extra != conflict.path) {
                meta += " \xC2\xB7 ";
                meta += extra.substr(conflict.path.size() + 1);
            }
            lines.add(cut_chars(std::move(meta), kValueChars), HistoryDetail::Tone::Dim);
            if (!conflict.base.is_null()) {
                lines.add("base: " + value_text(conflict.base), HistoryDetail::Tone::Dim);
            }
            lines.add(party_label("mine", conflict.mine_client, conflict.mine_machine) + ": " +
                      value_text(conflict.mine));
            lines.add(party_label("theirs", conflict.theirs_client, conflict.theirs_machine) +
                      ": " + value_text(conflict.theirs));
            lines.add(button_line({}, "history_resolve_mine", "Mine"));
            lines.add(button_line({}, "history_resolve_theirs", "Theirs"));
            if (conflict_takes_value(conflict.kind)) {
                const std::string placeholder =
                    conflict.kind == "text" ? "Replacement text" : "Replacement value";
                lines.add(field_line("history_resolve_value", placeholder,
                                     "history_resolve_use_value", "Use value"));
            }
            if (!history_resolve_error_.empty()) {
                lines.add(history_resolve_error_, HistoryDetail::Tone::Error);
            }
        }
    } else if (history_detail_.is_object()) {
        const json::Value* change = history_detail_.find("change");
        const HistoryRow row = change != nullptr ? row_of(*change) : HistoryRow{};
        lines.add(row.label);
        lines.add(detail_of(row, history_machine_id_, history_machine_), HistoryDetail::Tone::Dim);
        lines.add(button_line({}, "history_revert_change", "Revert change"));
        const json::Value* entries = history_detail_.find("entries");
        if (entries != nullptr && entries->is_array()) {
            for (const json::Value& entry : entries->as_array()) {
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
            const entt::entity old = world_.find("history_detail_text_" + number);
            if (old != entt::null) {
                world_.destroy(old);
            }
        }
        if (!line.field.empty()) {
            entt::entity input = world_.find(line.field);
            if (input == entt::null) {
                json::Value spec;
                spec["TextField"]["placeholder_text"] = line.field_placeholder;
                spec["Widget"]["sizing_horizontal"] = "expand_fill";
                input = make(line.field, spec);
            } else {
                ecs.get<world::TextField>(input).placeholder_text = line.field_placeholder;
                ecs.get<world::Widget>(input).visible = true;
            }
            parts.push_back(input);
            used.emplace_back(line.field);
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
                           "history_restore", "history_resolve_mine", "history_resolve_theirs",
                           "history_resolve_use_value"}) {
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
    if (std::find(used.begin(), used.end(), "history_resolve_value") == used.end()) {
        const entt::entity idle = world_.find("history_resolve_value");
        if (idle != entt::null) {
            ecs.get<world::Widget>(idle).visible = false;
        }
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
    if (pressed("history_conflicts_mode")) {
        show_history_conflicts(true);
        return;
    }
    if (pressed("history_resolve_mine") && !history_conflict_id_.empty()) {
        (void)resolve_conflict(history_conflict_id_, "mine");
        return;
    }
    if (pressed("history_resolve_theirs") && !history_conflict_id_.empty()) {
        (void)resolve_conflict(history_conflict_id_, "theirs");
        return;
    }
    if (pressed("history_resolve_use_value") && !history_conflict_id_.empty()) {
        const entt::entity field = world_.find("history_resolve_value");
        const std::string text =
            field != entt::null ? world_.ecs().get<world::TextField>(field).text : std::string{};
        (void)resolve_conflict_value(history_conflict_id_, text);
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
    for (const ui::UiEvent& event : ui::events(world_)) {
        if (event.kind != "pressed") {
            continue;
        }
        constexpr std::string_view kSnapRow = "history_snap_row_";
        constexpr std::string_view kConflictRow = "history_conflict_row_";
        const std::string_view id_view{event.id};
        if (id_view.starts_with(kSnapRow)) {
            const std::string_view number = id_view.substr(kSnapRow.size());
            std::size_t index = 0;
            const auto parsed =
                std::from_chars(number.data(), number.data() + number.size(), index);
            if (parsed.ec == std::errc{} && index < snapshot_rows_.size()) {
                select_snapshot(snapshot_rows_[index].id);
                return;
            }
        } else if (id_view.starts_with(kConflictRow)) {
            const std::string_view number = id_view.substr(kConflictRow.size());
            std::size_t index = 0;
            const auto parsed =
                std::from_chars(number.data(), number.data() + number.size(), index);
            if (parsed.ec == std::errc{} && index < shared_conflicts_.size()) {
                select_conflict(shared_conflicts_[index].id);
                return;
            }
        }
    }
    for (std::size_t i = 0;
         !history_snapshots_ && !history_conflicts_view_ && i < history_rows_.size(); ++i) {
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

void Editor::clear_history_list() {
    set_children(world_.find("history_list"), {});
    drop_snapshot_controls(0);
    drop_from("history_line_", 0);
    drop_from("history_strip_", 0);
    drop_from("history_row_", 0);
    drop_from("history_conflict_row_", 0);
    drop_from("history_superseded_", 0);
}

void Editor::show_history_snapshots(bool shown) {
    if ((shown == history_snapshots_ && !history_conflicts_view_) || history_off_) {
        return;
    }
    history_snapshots_ = shown;
    history_conflicts_view_ = false;
    history_conflict_id_.clear();
    history_resolve_error_.clear();
    history_dirty_ = true;
    history_rows_dirty_ = true;
    history_details_dirty_ = true;
    history_next_.clear();
    history_note_.clear();
    clear_history_list();
}

void Editor::show_history_conflicts(bool shown) {
    if (shown == history_conflicts_view_ || history_off_) {
        return;
    }
    history_conflicts_view_ = shown;
    if (shown) {
        history_snapshots_ = false;
    }
    history_dirty_ = true;
    history_rows_dirty_ = true;
    history_next_.clear();
    history_note_.clear();
    clear_history_list();
}

void Editor::read_conflicts() {
    ++history_calls_;
    history_dirty_ = false;
    history_edit_waiting_ = false;
    history_revision_ = session_->revision();
    history_next_.clear();
    const command::Reply reply = session_->call("history.conflicts", json::Object{});
    if (!reply.ok) {
        history_note_ = reply.message;
        history_message_.clear();
        return;
    }
    history_note_.clear();
    std::vector<HistoryConflictRow> rows;
    if (const json::Value* items = reply.value.find("conflicts");
        items != nullptr && items->is_array()) {
        rows.reserve(items->as_array().size());
        for (const json::Value& item : items->as_array()) {
            rows.push_back(conflict_row_of(item));
        }
    }
    json::Array superseded;
    if (const json::Value* items = reply.value.find("superseded");
        items != nullptr && items->is_array()) {
        superseded = items->as_array();
    }
    history_open_conflicts_ = static_cast<std::int64_t>(rows.size());
    if (rows != shared_conflicts_ || superseded != shared_superseded_) {
        shared_conflicts_ = std::move(rows);
        shared_superseded_ = std::move(superseded);
        history_rows_dirty_ = true;
        if (!history_conflict_id_.empty()) {
            const bool still_open = std::any_of(
                shared_conflicts_.begin(), shared_conflicts_.end(),
                [&](const HistoryConflictRow& item) { return item.id == history_conflict_id_; });
            if (!still_open) {
                history_conflict_id_.clear();
                history_resolve_error_.clear();
            }
            compose_history_details();
        }
    }
    if (shared_conflicts_.empty() && shared_superseded_.empty()) {
        history_note_ = "No conflicts";
    }
}

void Editor::show_conflict_rows() {
    auto& ecs = world_.ecs();
    std::vector<entt::entity> lines;
    lines.reserve(shared_conflicts_.size() + shared_superseded_.size() + 1);
    for (std::size_t i = 0; i < shared_conflicts_.size(); ++i) {
        const HistoryConflictRow& conflict = shared_conflicts_[i];
        const std::string number = std::to_string(i);
        std::string words = conflict_where(conflict);
        words += '\n';
        words += conflict.kind;
        words += " \xC2\xB7 ";
        words += short_id_of(conflict.id);
        std::string tip = words;
        tip += "\nmine: ";
        tip += conflict.mine_client;
        if (!conflict.mine_machine.empty()) {
            tip += " @ ";
            tip += conflict.mine_machine;
        }
        tip += "\ntheirs: ";
        tip += conflict.theirs_client;
        if (!conflict.theirs_machine.empty()) {
            tip += " @ ";
            tip += conflict.theirs_machine;
        }
        json::Value button;
        button["Button"]["text"] = std::move(words);
        button["Button"]["alignment"] = "left";
        button["Button"]["clip_text"] = true;
        button["Button"]["text_overrun_behavior"] = "trim_ellipsis";
        button["Button"]["flat"] = true;
        button["Widget"]["focus_mode"] = "none";
        button["Widget"]["sizing_horizontal"] = "expand_fill";
        button["Widget"]["tooltip_text"] = std::move(tip);
        const entt::entity row = make("history_conflict_row_" + number, button);
        auto& look = ecs.get<world::Button>(row);
        look.pressed = conflict.id == history_conflict_id_;
        look.flat = !look.pressed;
        lines.push_back(row);
    }
    drop_from("history_conflict_row_", shared_conflicts_.size());

    std::size_t note_count = 0;
    if (!shared_superseded_.empty()) {
        for (const json::Value& sup : shared_superseded_) {
            json::Value label;
            label["Label"]["text"] = cut_chars(superseded_text(sup), kValueChars);
            label["Label"]["wrap"] = "word_smart";
            label["Widget"]["sizing_horizontal"] = "expand_fill";
            label["Widget"]["theme_colors"]["font_color"] = color_json(kDimColor);
            lines.push_back(make("history_superseded_" + std::to_string(note_count++), label));
        }
    }
    drop_from("history_superseded_", note_count);
    set_children(world_.find("history_list"), lines);
}

void Editor::select_conflict(const std::string& id) {
    history_message_.clear();
    history_message_error_ = false;
    history_conflicts_.clear();
    history_resolve_error_.clear();
    if (!id.empty() && id == history_conflict_id_) {
        compose_history_details();
        return;
    }
    history_conflict_id_.clear();
    if (!id.empty()) {
        const auto found =
            std::find_if(shared_conflicts_.begin(), shared_conflicts_.end(),
                         [&](const HistoryConflictRow& item) { return item.id == id; });
        if (found != shared_conflicts_.end()) {
            history_selected_.clear();
            history_detail_ = json::Value{};
            close_snapshot();
            history_conflict_id_ = id;
            const entt::entity field = world_.find("history_resolve_value");
            if (field != entt::null) {
                world_.ecs().get<world::TextField>(field).text.clear();
            }
            world_.ecs()
                .get<world::ScrollBox>(world_.find("history_details_scroll"))
                .scroll_vertical = 0;
        }
    }
    press_history_rows();
    compose_history_details();
}

command::Reply Editor::resolve_conflict(const std::string& id, const std::string& take) {
    json::Value params;
    params["conflict"] = id;
    params["take"] = take;
    command::Reply reply = run("history.resolve", params);
    history_message_error_ = !reply.ok;
    if (!reply.ok) {
        history_message_ = reply.message;
        history_resolve_error_ = reply.message;
        compose_history_details();
        return reply;
    }
    history_resolve_error_.clear();
    history_conflict_id_.clear();
    const entt::entity field = world_.find("history_resolve_value");
    if (field != entt::null) {
        world_.ecs().get<world::TextField>(field).text.clear();
    }
    history_message_ = "Resolved conflict " + short_id_of(id);
    if (history_shown_ && !history_off_) {
        read_history_now();
        if (history_conflicts_view_) {
            const std::string saved_note = history_note_;
            read_changes(false);
            history_note_ = saved_note;
        }
    }
    compose_history_details();
    return reply;
}

command::Reply Editor::resolve_conflict_value(const std::string& id, const std::string& text) {
    const auto found = std::find_if(shared_conflicts_.begin(), shared_conflicts_.end(),
                                    [&](const HistoryConflictRow& item) { return item.id == id; });
    const std::string_view kind =
        found != shared_conflicts_.end() ? std::string_view{found->kind} : std::string_view{};
    json::Value val;
    if (kind == "text") {
        val = json::Value(text);
    } else {
        auto parsed = json::parse(text);
        if (parsed) {
            val = std::move(parsed).value();
        } else {
            val = json::Value(text);
        }
    }
    json::Value params;
    params["conflict"] = id;
    params["value"] = std::move(val);
    command::Reply reply = run("history.resolve", params);
    history_message_error_ = !reply.ok;
    if (!reply.ok) {
        history_message_ = reply.message;
        history_resolve_error_ = reply.message;
        compose_history_details();
        return reply;
    }
    history_resolve_error_.clear();
    history_conflict_id_.clear();
    const entt::entity field = world_.find("history_resolve_value");
    if (field != entt::null) {
        world_.ecs().get<world::TextField>(field).text.clear();
    }
    history_message_ = "Resolved conflict " + short_id_of(id);
    if (history_shown_ && !history_off_) {
        read_history_now();
        if (history_conflicts_view_) {
            const std::string saved_note = history_note_;
            read_changes(false);
            history_note_ = saved_note;
        }
    }
    compose_history_details();
    return reply;
}

void Editor::read_snapshots(bool more) {
    ++history_calls_;
    json::Value params;
    params["snapshots"] = true;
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
    snapshot_cursor_ = 0;
    if (snapshot_rows_.empty()) {
        history_note_ = "No snapshots yet";
    }
}

void Editor::drop_snapshot_controls(std::size_t from) {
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
        auto& look = world_.ecs().get<world::Button>(text);
        look.pressed = snap.id == history_snapshot_;
        look.flat = !look.pressed;

        json::Value line;
        line["StackBox"] = json::Object{};
        line["Widget"]["sizing_horizontal"] = "expand_fill";
        line["Widget"]["theme_constants"]["separation"] = std::int64_t{4};
        lines.push_back(make("history_snap_line_" + number, line));
    }
    drop_snapshot_controls(snapshot_rows_.size());
    snapshot_made_ = snapshot_rows_.size();
    for (std::size_t i = 0; i < snapshot_rows_.size(); ++i) {
        show_snapshot_picture(i);
    }
    set_children(world_.find("history_list"), lines);
}

void Editor::show_snapshot_picture(std::size_t row) {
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
            snapshot_pictures_.emplace(id, false);
            ++snapshot_cursor_;
            continue;
        }
        ++snapshot_cursor_;
        (void)fetch_snapshot(id, nullptr, false);
        show_snapshot_picture(row);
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
        return shown;
    }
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
    const json::Value* png = shown.value.find("png");
    if (png != nullptr && png->is_string()) {
        const std::optional<std::string> bytes = base64_decode(png->as_string());
        if (bytes.has_value()) {
            Result<render::Image> image = render::decode_image(*bytes);
            if (image.ok()) {
                if (!kept) {
                    kept = keep(picture_path(key), thumbnail_of(image.value()));
                }
                if (open) {
                    snapshot_picture_open_ = keep(kOpenPicture, std::move(image).value());
                }
            }
        }
    }
    snapshot_pictures_[key] = kept;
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
    history_resolve_error_.clear();
    if (!id.empty() && id == history_snapshot_) {
        compose_history_details();
        return;
    }
    close_snapshot();
    if (!id.empty()) {
        history_selected_.clear();
        history_conflict_id_.clear();
        history_detail_ = json::Value{};
        history_revert_id_.clear();
        SnapshotRow row;
        if (const SnapshotRow* known = snapshot_row(id); known != nullptr) {
            row = *known;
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
        close_snapshot();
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
        read_history_now();
    }
    return reply;
}

}
