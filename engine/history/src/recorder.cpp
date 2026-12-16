#include "slash/history/recorder.hpp"

#include "paths.hpp"

#include "slash/core/sha256.hpp"
#include "slash/core/time.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <string_view>
#include <utility>

namespace slash::history {
namespace {

using detail::join_path;

std::int64_t system_now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// Days since 1970-01-01 of a civil date, after Howard Hinnant's algorithm (public domain).
std::int64_t days_from_civil(std::int64_t year, std::int64_t month, std::int64_t day) {
    year -= month <= 2 ? 1 : 0;
    const std::int64_t era = (year >= 0 ? year : year - 399) / 400;
    const std::int64_t yoe = year - (era * 400);
    const std::int64_t doy = (((153 * (month + (month > 2 ? -3 : 9))) + 2) / 5) + day - 1;
    const std::int64_t doe = (yoe * 365) + (yoe / 4) - (yoe / 100) + doy;
    return (era * 146097) + doe - 719468;
}

// Parses "YYYY-MM-DDTHH:MM:SS.mmmZ" back to Unix milliseconds, for reopening a writer's log.
std::optional<std::int64_t> parse_utc_time(std::string_view text) {
    if (text.size() != 24 || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
        text[13] != ':' || text[16] != ':' || text[19] != '.' || text[23] != 'Z') {
        return std::nullopt;
    }
    const auto number = [&](std::size_t at, std::size_t length) -> std::optional<std::int64_t> {
        std::int64_t value = 0;
        for (std::size_t i = at; i < at + length; ++i) {
            if (std::isdigit(static_cast<unsigned char>(text[i])) == 0) {
                return std::nullopt;
            }
            value = (value * 10) + (text[i] - '0');
        }
        return value;
    };
    const auto year = number(0, 4);
    const auto month = number(5, 2);
    const auto day = number(8, 2);
    const auto hour = number(11, 2);
    const auto minute = number(14, 2);
    const auto second = number(17, 2);
    const auto millis = number(20, 3);
    if (!year || !month || !day || !hour || !minute || !second || !millis || *month < 1 ||
        *month > 12 || *day < 1 || *day > 31 || *hour > 23 || *minute > 59 || *second > 60) {
        return std::nullopt;
    }
    const std::int64_t seconds =
        (days_from_civil(*year, *month, *day) * 86400) + (*hour * 3600) + (*minute * 60) + *second;
    return (seconds * 1000) + *millis;
}

} // namespace

Result<std::unique_ptr<Recorder>> Recorder::open(RecorderOptions options) {
    if (options.writer.machine.empty() || options.writer.session.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "a history writer needs a machine and a session");
    }
    if (options.settings.dir.empty()) {
        options.settings.dir =
            options.settings.mode == Settings::Mode::Shared ? "history" : ".slash/history";
    }
    auto opened = Store::open(join_path(options.project_root, options.settings.dir));
    if (!opened) {
        return opened.error();
    }
    std::unique_ptr<Recorder> recorder(new Recorder(std::move(options), std::move(opened).value()));
    auto lines = recorder->store_.read_log(recorder->options_.writer);
    if (!lines) {
        return lines.error();
    }
    bool has_entry = false;
    std::int64_t last_change = 0;
    std::string last_client;
    std::int64_t last_ms = 0;
    bool parsed_time = false;
    for (const json::Value& line : lines.value()) {
        if (!line.is_object()) {
            continue;
        }
        if (const json::Value* n = line.find("n"); n != nullptr && n->is_int()) {
            recorder->next_n_ = std::max(recorder->next_n_, n->as_int());
        }
        const json::Value* id = line.find("id");
        if (id != nullptr && id->is_string() && !id->as_string().empty()) {
            has_entry = true;
            if (const json::Value* change = line.find("change");
                change != nullptr && change->is_int()) {
                last_change = std::max(last_change, change->as_int());
            }
            last_client = json::string_at(line, "client");
            if (const auto parsed = parse_utc_time(json::string_at(line, "time"))) {
                last_ms = *parsed;
                parsed_time = true;
            } else {
                parsed_time = false;
            }
        }
    }
    recorder->last_change_ = last_change;
    if (has_entry && parsed_time) {
        recorder->open_change_ = last_change;
        recorder->open_client_ = std::move(last_client);
        recorder->last_entry_ms_ = last_ms;
    }
    return recorder;
}

std::int64_t Recorder::now() const {
    return options_.clock ? options_.clock() : system_now();
}

Result<json::Value> Recorder::take_seen() {
    // Listing the store's logs and statting each costs more the more sessions there are, so it is
    // done at most once a second; a "seen" that lags by a second only claims less than was seen.
    const std::int64_t time = now();
    if (seen_checked_ && time >= seen_checked_ms_ && time - seen_checked_ms_ < kSeenRefreshMs) {
        return seen_;
    }
    auto writers = store_.writers();
    if (!writers) {
        return writers.error();
    }
    json::Object seen;
    std::map<std::string, SeenCache, std::less<>> listed;
    for (const Writer& writer : writers.value()) {
        const std::string key = writer.key();
        if (key == options_.writer.key()) {
            continue;
        }
        if (auto cached = seen_cache_.find(key); cached != seen_cache_.end()) {
            listed.emplace(key, std::move(cached->second));
        }
        const std::string path =
            join_path(join_path(store_.dir(), "logs/" + writer.machine), writer.session + ".jsonl");
        const auto stamp = platform::file_stamp(path);
        SeenCache& cache = listed[key];
        if (!stamp) {
            cache.stamp.reset();
            cache.n.reset();
            continue;
        }
        if (!cache.stamp.has_value() || !(*cache.stamp == *stamp)) {
            auto lines = store_.read_log(writer);
            if (!lines) {
                return lines.error();
            }
            cache.stamp = stamp;
            cache.n.reset();
            for (auto it = lines.value().rbegin(); it != lines.value().rend(); ++it) {
                if (!it->is_object()) {
                    continue;
                }
                const json::Value* n = it->find("n");
                if (n != nullptr && n->is_int()) {
                    cache.n = n->as_int();
                    break;
                }
            }
        }
        if (cache.n.has_value()) {
            seen[key] = *cache.n;
        }
    }
    seen_cache_ = std::move(listed); // Writers no longer listed are dropped.
    seen_ = json::Value(std::move(seen));
    seen_checked_ = true;
    seen_checked_ms_ = time;
    return seen_;
}

Result<json::Value> Recorder::inline_world(const WorldChange& world) {
    json::Value root = world.to_json();
    const auto inline_value = [this](json::Value& value) -> Result<void> {
        const std::string compact = json::write(value, json::Style::Compact);
        if (compact.size() <= kInlineValueBytes) {
            return {};
        }
        auto hash = store_.put(compact);
        if (!hash) {
            return hash.error();
        }
        json::Object reference;
        reference["$object"] = hash.value();
        value = json::Value(std::move(reference));
        return {};
    };

    if (json::Value* changed = root.find("changed"); changed != nullptr && changed->is_object()) {
        for (auto& [entity_id, entity] : changed->as_object()) {
            if (!entity.is_object()) {
                continue;
            }
            for (auto& [component, component_object] : entity.as_object()) {
                if (!component_object.is_object()) {
                    continue;
                }
                for (auto& [pointer, entry] : component_object.as_object()) {
                    if (!entry.is_object()) {
                        continue;
                    }
                    for (const char* side : {"before", "after"}) {
                        json::Value* value = entry.find(side);
                        if (value != nullptr) {
                            if (auto result = inline_value(*value); !result) {
                                return result.error();
                            }
                        }
                    }
                }
            }
        }
    }
    for (const char* part : {"added", "removed"}) {
        json::Value* section = root.find(part);
        if (section == nullptr || !section->is_object()) {
            continue;
        }
        for (auto& [entity_id, entity] : section->as_object()) {
            if (auto result = inline_value(entity); !result) {
                return result.error();
            }
        }
    }
    return root;
}

Result<std::string> Recorder::record(EntryInput input) {
    if (paused_) {
        return std::string{};
    }
    const std::int64_t now_ms = now();
    const bool starts_new = !open_change_.has_value() || input.client != open_client_ ||
                            (now_ms - last_entry_ms_ > kChangeIdleMs);
    const std::int64_t change_no = starts_new ? last_change_ + 1 : *open_change_;
    const std::int64_t n = next_n_ + 1;

    json::Object body;
    body["n"] = n;
    body["time"] = slash::format_utc_time(now_ms);
    body["client"] = input.client;
    body["change"] = change_no;
    body["command"] = input.command;
    body["params"] = input.params;
    auto seen = take_seen();
    if (!seen) {
        return seen.error();
    }
    body["seen"] = std::move(seen).value();
    if (!input.world.empty()) {
        auto world = inline_world(input.world);
        if (!world) {
            return world.error();
        }
        body["world"] = std::move(world).value();
    }
    if (!input.files.empty()) {
        json::Object files;
        for (const FileEdit& edit : input.files) {
            json::Array pair;
            if (edit.before.has_value()) {
                auto hash = store_.put(edit.before.value());
                if (!hash) {
                    return hash.error();
                }
                pair.emplace_back(hash.value());
            } else {
                pair.emplace_back(nullptr);
            }
            if (edit.after.has_value()) {
                auto hash = store_.put(edit.after.value());
                if (!hash) {
                    return hash.error();
                }
                pair.emplace_back(hash.value());
            } else {
                pair.emplace_back(nullptr);
            }
            files[edit.path] = json::Value(std::move(pair));
        }
        body["files"] = json::Value(std::move(files));
    }
    if (input.draft) {
        body["draft"] = true;
    }
    if (!input.extra.is_null()) {
        if (!input.extra.is_object()) {
            return make_error(ErrorCode::InvalidArgument,
                              "an entry's extra fields must be an object");
        }
        for (const auto& [key, value] : input.extra.as_object()) {
            if (key == "id") {
                return make_error(ErrorCode::InvalidArgument,
                                  "an entry's extra fields cannot set \"id\"");
            }
            body[key] = value;
        }
    }
    json::Value body_value(std::move(body));
    const std::string digest = sha256_hex(json::write(body_value, json::Style::Compact));
    json::Object line = body_value.as_object();
    line["id"] = digest;
    auto appended = store_.append(options_.writer, json::Value(std::move(line)));
    if (!appended) {
        return appended.error();
    }
    next_n_ = n;
    last_change_ = change_no;
    open_change_ = change_no;
    open_client_ = input.client;
    last_entry_ms_ = now_ms;
    return digest;
}

void Recorder::close_change() noexcept {
    open_change_.reset();
    open_client_.clear();
    last_entry_ms_ = 0;
}

Result<void> Recorder::label(std::string text) {
    if (paused_) {
        return {};
    }
    if (!open_change_.has_value()) {
        return make_error(ErrorCode::InvalidArgument, "no history change is open to label");
    }
    json::Object label_object;
    label_object["change"] = *open_change_;
    label_object["text"] = text;
    json::Object line;
    line["label"] = json::Value(std::move(label_object));
    line["time"] = slash::format_utc_time(now());
    line["client"] = open_client_;
    return store_.append(options_.writer, json::Value(std::move(line)));
}

void Recorder::pause() noexcept {
    paused_ = true;
}

void Recorder::resume() noexcept {
    paused_ = false;
}

Result<void> Recorder::dropped(std::string scene, const json::Value& world, std::string client) {
    if (paused_) {
        return {};
    }
    const std::string compact = json::write(world, json::Style::Compact);
    auto hash = store_.put(compact);
    if (!hash) {
        return hash.error();
    }
    json::Object reference;
    reference["$object"] = hash.value();
    json::Object dropped_object;
    dropped_object["scene"] = scene;
    dropped_object["world"] = json::Value(std::move(reference));
    json::Object line;
    line["dropped"] = json::Value(std::move(dropped_object));
    line["time"] = slash::format_utc_time(now());
    line["client"] = client;
    return store_.append(options_.writer, json::Value(std::move(line)));
}

Store& Recorder::store() noexcept {
    return store_;
}

const Writer& Recorder::writer() const noexcept {
    return options_.writer;
}

const RecorderOptions& Recorder::options() const noexcept {
    return options_;
}

std::optional<std::int64_t> Recorder::open_change() const noexcept {
    return open_change_;
}

} // namespace slash::history
