#pragma once

#include "slash/accessibility/accessibility.hpp"
#include "slash/accessibility/mobile.hpp"
#include "slash/core/json.hpp"
#include "slash/ui/ui.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slash::accessibility::detail {

inline std::string id_text(std::uint64_t id) {
    return std::to_string(id);
}

inline bool takes(const Node& node, std::string_view action) {
    return std::ranges::find(node.actions, action) != node.actions.end();
}

inline bool has_flag(const Node& node, std::string_view flag) {
    return std::ranges::find(node.flags, flag) != node.flags.end();
}

inline bool is_field(const Node& node) {
    return node.role == "text_field" || node.role == "multiline_text_field";
}

inline std::u16string utf8_to_utf16(std::string_view text) {
    std::u16string out;
    out.reserve(text.size());
    std::size_t at = 0;
    while (at < text.size()) {
        const auto lead = static_cast<unsigned char>(text[at]);
        char32_t point = 0;
        std::size_t length = 0;
        if (lead < 0x80) {
            point = lead;
            length = 1;
        } else if (lead >= 0xC2 && lead <= 0xDF) {
            point = lead & 0x1FU;
            length = 2;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            point = lead & 0x0FU;
            length = 3;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            point = lead & 0x07U;
            length = 4;
        }
        bool valid = length != 0 && at + length <= text.size();
        for (std::size_t i = 1; valid && i < length; ++i) {
            const auto next = static_cast<unsigned char>(text[at + i]);
            valid = (next & 0xC0U) == 0x80U;
            point = (point << 6U) | (next & 0x3FU);
        }
        if (valid && length == 3) {
            valid = point >= 0x800 && (point < 0xD800 || point > 0xDFFF);
        } else if (valid && length == 4) {
            valid = point >= 0x10000 && point <= 0x10FFFF;
        }
        if (!valid) {
            out.push_back(u'\uFFFD');
            ++at;
            continue;
        }
        at += length;
        if (point >= 0x10000) {
            point -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (point >> 10U)));
            out.push_back(static_cast<char16_t>(0xDC00 + (point & 0x3FFU)));
        } else {
            out.push_back(static_cast<char16_t>(point));
        }
    }
    return out;
}

inline std::string utf16_to_utf8(std::u16string_view text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t at = 0; at < text.size(); ++at) {
        char32_t point = text[at];
        if (point >= 0xD800 && point <= 0xDBFF && at + 1 < text.size() && text[at + 1] >= 0xDC00 &&
            text[at + 1] <= 0xDFFF) {
            point = 0x10000 + ((point - 0xD800) << 10U) + (text[at + 1] - 0xDC00U);
            ++at;
        } else if (point >= 0xD800 && point <= 0xDFFF) {
            point = 0xFFFD;
        }
        if (point < 0x80) {
            out.push_back(static_cast<char>(point));
        } else if (point < 0x800) {
            out.push_back(static_cast<char>(0xC0U | (point >> 6U)));
            out.push_back(static_cast<char>(0x80U | (point & 0x3FU)));
        } else if (point < 0x10000) {
            out.push_back(static_cast<char>(0xE0U | (point >> 12U)));
            out.push_back(static_cast<char>(0x80U | ((point >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (point & 0x3FU)));
        } else {
            out.push_back(static_cast<char>(0xF0U | (point >> 18U)));
            out.push_back(static_cast<char>(0x80U | ((point >> 12U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | ((point >> 6U) & 0x3FU)));
            out.push_back(static_cast<char>(0x80U | (point & 0x3FU)));
        }
    }
    return out;
}

inline std::string number_text(double value) {
    if (std::abs(value) < 1e15 && value == static_cast<double>(static_cast<std::int64_t>(value))) {
        return std::to_string(static_cast<std::int64_t>(value));
    }
    return json::write(json::Value(value), json::Style::Compact);
}

inline std::optional<std::uint64_t> id_of(const std::string& text) {
    std::uint64_t id = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return id;
}

[[nodiscard]] inline bool equal_without_selection(const Node& a, const Node& b) {
    if (a.selection == b.selection) {
        return a == b;
    }
    Node copy = b;
    copy.selection = a.selection;
    return a == copy;
}

[[nodiscard]] inline std::vector<std::size_t> changed_without_selection(const Snapshot& before,
                                                                        const Snapshot& now) {
    std::unordered_map<std::uint64_t, const Node*> sent;
    sent.reserve(before.nodes.size());
    for (const auto& [id, node] : before.nodes) {
        sent.emplace(id, &node);
    }
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < now.nodes.size(); ++i) {
        const auto& [id, node] = now.nodes[i];
        const auto found = sent.find(id);
        if (found == sent.end() || !equal_without_selection(*found->second, node)) {
            out.push_back(i);
        }
    }
    return out;
}

[[nodiscard]] inline std::string ios_spoken_text(const IosElement& element) {
    std::string said = element.label;
    if (!element.value.empty()) {
        said += (said.empty() ? "" : ", ") + element.value;
    }
    return said;
}

[[nodiscard]] inline std::vector<std::string>
ios_announcements(const Snapshot& before, const Snapshot& now,
                  const std::vector<std::size_t>& changed_nodes) {
    if (before.nodes.empty()) {
        return {};
    }
    std::unordered_map<std::uint64_t, const Node*> prev_by_id;
    prev_by_id.reserve(before.nodes.size());
    for (const auto& [id, node] : before.nodes) {
        prev_by_id.emplace(id, &node);
    }
    std::unordered_map<std::uint64_t, std::uint64_t> parents;
    std::unordered_map<std::uint64_t, const Node*> by_id;
    by_id.reserve(now.nodes.size());
    for (const auto& [id, node] : now.nodes) {
        by_id.emplace(id, &node);
        for (const std::uint64_t child : node.children) {
            parents.emplace(child, id);
        }
    }
    const auto live = [&](std::uint64_t id) {
        for (std::size_t steps = 0; steps <= now.nodes.size(); ++steps) {
            const auto node = by_id.find(id);
            if (node != by_id.end() && node->second->live != "off" && !node->second->live.empty()) {
                return true;
            }
            const auto parent = parents.find(id);
            if (parent == parents.end()) {
                return false;
            }
            id = parent->second;
        }
        return false;
    };
    std::vector<std::string> out;
    for (const std::size_t at : changed_nodes) {
        const auto& [id, node] = now.nodes[at];
        const auto prev = prev_by_id.find(id);
        if (prev == prev_by_id.end()) {
            continue;
        }
        const IosElement made = ios_element(node);
        if (!made.element || !live(id)) {
            continue;
        }
        const std::string said = ios_spoken_text(made);
        const std::string prev_said = ios_spoken_text(ios_element(*prev->second));
        if (!said.empty() && said != prev_said) {
            out.push_back(said);
        }
    }
    return out;
}

template <class Fields>
json::Value changes(const Snapshot& before, const Snapshot& now, Fields fields) {
    std::unordered_map<std::uint64_t, const Node*> kept;
    kept.reserve(now.nodes.size());
    for (const auto& [id, node] : now.nodes) {
        kept.emplace(id, &node);
    }
    json::Array removed;
    for (const auto& [id, node] : before.nodes) {
        if (!kept.contains(id)) {
            removed.emplace_back(id_text(id));
        }
    }
    json::Array set;
    for (const std::size_t at : changed_without_selection(before, now)) {
        const auto& [id, node] = now.nodes[at];
        json::Object item = fields(node);
        json::Array bounds;
        if (node.bounds) {
            for (const double edge : *node.bounds) {
                bounds.emplace_back(edge);
            }
        }
        json::Array children;
        for (const std::uint64_t child : node.children) {
            children.emplace_back(id_text(child));
        }
        item.insert_or_assign("id", id_text(id));
        item.insert_or_assign("bounds", std::move(bounds));
        item.insert_or_assign("children", std::move(children));
        set.emplace_back(std::move(item));
    }
    json::Object out;
    if (!removed.empty()) {
        out.emplace("remove", std::move(removed));
    }
    if (!set.empty()) {
        out.emplace("set", std::move(set));
    }
    if (before.nodes.empty() || before.focus != now.focus) {
        out.emplace("focus", id_text(now.focus));
    }
    return {std::move(out)};
}

struct GuardState {
    Snapshot sent;
    Vec2 viewport{0.0F, 0.0F};
    bool reading = false;
};

struct SupportDecision {
    bool publish = false;
    bool screen_reader_active = false;
};

inline void sync_screen_reader_active(world::World& world, bool active) {
    if (ui::Settings settings = ui::settings(world); settings.screen_reader_active != active) {
        settings.screen_reader_active = active;
        ui::set_settings(world, settings);
    }
}

[[nodiscard]] inline bool should_publish(const ui::Settings& settings, bool reading) {
    return settings.accessibility_support == "always" ||
           (settings.accessibility_support == "auto" && reading);
}

[[nodiscard]] inline SupportDecision mobile_support_decision(const ui::Settings& settings,
                                                             bool os_reading) {
    if (settings.accessibility_support == "disabled") {
        return {.publish = false, .screen_reader_active = false};
    }
    if (settings.accessibility_support == "always") {
        return {.publish = true, .screen_reader_active = os_reading};
    }
    if (settings.accessibility_support == "auto") {
        return {.publish = os_reading, .screen_reader_active = os_reading};
    }
    return {.publish = false, .screen_reader_active = false};
}

enum class WebTrigger : std::uint8_t { Hidden, Armed };

struct WebState {
    GuardState guard;
    WebTrigger trigger = WebTrigger::Armed;
    bool activated = false;
    bool moved = true;
};

[[nodiscard]] inline WebTrigger desired_web_trigger(const ui::Settings& settings, bool activated) {
    return settings.accessibility_support == "auto" && !activated ? WebTrigger::Armed
                                                                  : WebTrigger::Hidden;
}

template <class DrainFn, class ActiveFn, class SnapshotFn, class ApplyFn, class ClearFn>
bool update_guarded(GuardState& state, DrainFn&& drain, ActiveFn&& active_fn,
                    SnapshotFn&& snapshot_fn, ApplyFn&& apply_fn, ClearFn&& clear_fn) {
    std::forward<DrainFn>(drain)();
    const bool reading = static_cast<bool>(std::forward<ActiveFn>(active_fn)());
    if (!reading) {
        if (state.reading || !state.sent.nodes.empty()) {
            std::forward<ClearFn>(clear_fn)(state.sent);
            state.sent = {};
            state.viewport = {0.0F, 0.0F};
        }
        state.reading = false;
        return false;
    }
    state.reading = true;
    Snapshot now = std::forward<SnapshotFn>(snapshot_fn)();
    std::forward<ApplyFn>(apply_fn)(state.sent, now);
    state.sent = std::move(now);
    return true;
}

template <class DrainFn, class OsReadingFn, class SettingsFn, class SnapshotFn, class ApplyFn,
          class ClearFn, class SyncFn>
bool update_mobile(GuardState& state, DrainFn&& drain, OsReadingFn&& os_reading_fn,
                   SettingsFn&& settings_fn, SnapshotFn&& snapshot_fn, ApplyFn&& apply_fn,
                   ClearFn&& clear_fn, SyncFn&& sync_active) {
    std::optional<SupportDecision> deferred_sync;
    const auto active_fn = [&] {
        const bool os_reading = static_cast<bool>(std::forward<OsReadingFn>(os_reading_fn)());
        const ui::Settings settings = std::forward<SettingsFn>(settings_fn)();
        const SupportDecision decision = mobile_support_decision(settings, os_reading);
        const bool clearing = !decision.publish && (state.reading || !state.sent.nodes.empty());
        const bool os_deactivation = clearing && settings.accessibility_support == "auto";
        if (os_deactivation) {
            deferred_sync = decision;
        } else {
            std::forward<SyncFn>(sync_active)(decision.screen_reader_active);
        }
        return decision.publish;
    };
    const bool updated = update_guarded(
        state, std::forward<DrainFn>(drain), active_fn, std::forward<SnapshotFn>(snapshot_fn),
        std::forward<ApplyFn>(apply_fn), std::forward<ClearFn>(clear_fn));
    if (deferred_sync) {
        std::forward<SyncFn>(sync_active)(deferred_sync->screen_reader_active);
    }
    return updated;
}

template <class DrainFn, class SettingsFn, class SnapshotFn, class ApplyFn, class ResetFn,
          class SyncFn>
bool update_web(WebState& state, DrainFn&& drain, SettingsFn&& settings_fn,
                SnapshotFn&& snapshot_fn, ApplyFn&& apply_fn, ResetFn&& reset_fn,
                SyncFn&& sync_active) {
    std::forward<DrainFn>(drain)();
    const ui::Settings settings = std::forward<SettingsFn>(settings_fn)();
    if (settings.accessibility_support == "disabled") {
        state.activated = false;
    }
    std::forward<SyncFn>(sync_active)(state.activated);
    const bool reading = should_publish(settings, state.activated);
    const WebTrigger want_trigger = desired_web_trigger(settings, state.activated);
    bool cleared = false;
    const auto active_fn = [&] { return reading; };
    const auto clear_fn = [&](const Snapshot& /*before*/) {
        cleared = true;
        std::forward<ResetFn>(reset_fn)(want_trigger == WebTrigger::Armed);
        state.trigger = want_trigger;
        state.moved = true;
    };
    const bool updated = update_guarded(
        state.guard, [] {}, active_fn, std::forward<SnapshotFn>(snapshot_fn),
        std::forward<ApplyFn>(apply_fn), clear_fn);
    if (updated) {
        state.trigger = WebTrigger::Hidden;
    } else if (!cleared && state.trigger != want_trigger) {
        std::forward<ResetFn>(reset_fn)(want_trigger == WebTrigger::Armed);
        state.trigger = want_trigger;
    }
    return updated;
}

}
