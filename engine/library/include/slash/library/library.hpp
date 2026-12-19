#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::library {

inline constexpr std::string_view kDirVariable = "SLASH_LIBRARY_DIR";

[[nodiscard]] std::string default_dir();

[[nodiscard]] Result<void> write_whole(const std::string& path, std::string_view contents);

inline constexpr std::size_t kShortId = 12;
inline constexpr std::size_t kMinIdPrefix = 6;

struct Feedback {
    std::string verdict;
    std::string reason;
    std::string source;
};

struct Stem {
    std::string name;
    std::string id;
};

struct Record {
    std::string id;
    std::string type;
    std::string format;
    std::int64_t bytes = 0;
    int width = 0;
    int height = 0;
    double seconds = 0.0;
    int channels = 0;
    int sample_rate = 0;
    std::array<double, 3> size{};
    std::int64_t triangles = 0;
    std::array<double, 3> pivot{};
    std::vector<std::string> parts;
    std::vector<std::string> points;
    std::string description;
    std::vector<std::string> tags;
    json::Value request;
    std::string generator;
    std::string model;
    std::optional<std::int64_t> seed;
    std::string license;
    std::string author;
    std::string parent;
    std::vector<Feedback> feedback;
    double bpm = 0.0;
    int beat_count = 0;
    int bar_beats = 0;
    std::string key;
    std::vector<Stem> stems;
    std::string track;
    std::vector<std::string> uses;
    double seam = 0.0;
    json::Value checks;
    std::string source;
    std::string source_sha256;
    json::Value cleanup;
};

inline constexpr std::size_t kMaxFeedback = 20;

void add_feedback(Record& record, Feedback feedback);
[[nodiscard]] int net_feedback(const Record& record) noexcept;
[[nodiscard]] bool repeats_last(const Record& record, const Feedback& feedback);

[[nodiscard]] json::Value to_json(const Record& record);
[[nodiscard]] Result<Record> record_from_json(const json::Value& value);

[[nodiscard]] std::string_view type_of(std::string_view extension);
[[nodiscard]] bool holds(std::string_view type, std::string_view extension);

[[nodiscard]] Result<void>
describe_file(std::string_view data, std::string_view path, Record& record,
              const std::function<Result<std::string>(std::string_view path)>& read = {});

inline constexpr std::string_view kAssetRef = "asset:";

[[nodiscard]] std::string asset_ref(const Record& record);
[[nodiscard]] std::string_view ref_id(std::string_view model);
[[nodiscard]] std::string_view ref_id_of(const json::Value& model);
[[nodiscard]] std::vector<json::Value*> model_refs(json::Value& recipe);

struct AssetRef {
    json::Value* value = nullptr;
    std::string role;
};

[[nodiscard]] std::vector<AssetRef> asset_refs(json::Value& doc, std::string_view path);

using AssetBytes = std::function<Result<std::string>(std::string_view id)>;
[[nodiscard]] std::function<Result<std::string>(std::string_view path)> part_reader(AssetBytes get);

class Library {
public:
    explicit Library(std::string dir);

    [[nodiscard]] const std::string& dir() const noexcept { return dir_; }

    [[nodiscard]] Result<Record> put(std::string_view data, Record record) const;
    [[nodiscard]] Result<void> update(const Record& record) const;
    [[nodiscard]] Result<Record> get(std::string_view id) const;
    [[nodiscard]] Result<std::string> read(const Record& record) const;
    [[nodiscard]] Result<std::vector<Record>> all() const;

    [[nodiscard]] std::optional<std::string> find_request(std::string_view key) const;
    [[nodiscard]] Result<void> remember_request(std::string_view key, std::string_view id) const;
    [[nodiscard]] std::vector<std::string> requests_for(std::string_view id) const;

private:
    [[nodiscard]] std::string file_path(const Record& record) const;
    [[nodiscard]] std::string record_path(std::string_view id) const;

    std::string dir_;
};

[[nodiscard]] std::function<Result<std::string>(std::string_view path)>
part_reader(const Library& library);

[[nodiscard]] std::string request_key(std::string_view generator, std::string_view model,
                                      const json::Value& request);

struct Query {
    std::string text{};              // NOLINT(readability-redundant-member-init): words to find
    std::vector<std::string> tags{}; // NOLINT(readability-redundant-member-init): all required
    std::string type{};              // NOLINT(readability-redundant-member-init): "" for any
    std::size_t limit = 10;
};

struct Match {
    const Record* record = nullptr;
    double score = 0.0;
};

inline constexpr double kFeedbackStep = 0.05;

[[nodiscard]] std::vector<Match> search(std::span<const Record> records, const Query& query);

}
