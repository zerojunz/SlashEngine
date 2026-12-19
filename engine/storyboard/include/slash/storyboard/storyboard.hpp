#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::storyboard {

inline constexpr std::string_view kFolder = "storyboard/";
inline constexpr std::string_view kJournalPath = "storyboard/journal.jsonl";
inline constexpr std::int64_t kFormat = 1;
inline constexpr std::size_t kMaxNameLength = 64;

enum class FieldType : std::uint8_t {
    Text,
    Number,
    Integer,
    Ref,
    Refs,
    Texts,
    Paths,
    Colors,
    Choice,
    Data,
};

struct Field {
    std::string_view name{}; // NOLINT(readability-redundant-member-init)
    FieldType type = FieldType::Text;
    std::string_view doc{};                  // NOLINT(readability-redundant-member-init)
    std::string_view ref_kind{};             // NOLINT(readability-redundant-member-init)
    std::vector<std::string_view> choices{}; // NOLINT(readability-redundant-member-init)
    json::Value (*schema)() = nullptr;
};

struct Kind {
    std::string_view name{};     // NOLINT(readability-redundant-member-init)
    std::string_view file{};     // NOLINT(readability-redundant-member-init)
    std::string_view doc{};      // NOLINT(readability-redundant-member-init)
    std::vector<Field> fields{}; // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] const std::vector<std::string_view>& files();
[[nodiscard]] std::string file_path(std::string_view file);
[[nodiscard]] const std::vector<Kind>& kinds();
[[nodiscard]] const std::vector<Field>& common_fields();
[[nodiscard]] const Kind* find_kind(std::string_view name);
[[nodiscard]] const Kind* kind_of(std::string_view id);

[[nodiscard]] std::string id_error(std::string_view id);

[[nodiscard]] json::Value file_schema();
[[nodiscard]] json::Value kind_schema(const Kind& kind);

void validate_entry(const Kind& kind, const json::Value& entry, std::string_view pointer,
                    std::vector<json::ValidationError>& errors);
[[nodiscard]] std::vector<json::ValidationError> validate_file(std::string_view file,
                                                               const json::Value& document);
[[nodiscard]] std::string format_file(const json::Object& entries);

[[nodiscard]] std::string version(const json::Value& entry);

struct Reference {
    std::string target;
    std::string path;
    std::string_view kind;
};
[[nodiscard]] std::vector<Reference> references(const Kind& kind, const json::Value& entry);
[[nodiscard]] std::string reference_error(const json::Object& entries, const Reference& reference);
[[nodiscard]] std::string unknown_entry(const json::Object& entries, std::string_view id);

using Reader = std::function<Result<std::optional<std::string>>(std::string_view path)>;

struct FileError {
    std::string file;
    std::string path;
    std::string message;
};
struct Loaded {
    json::Object entries;
    std::vector<FileError> errors;
};
[[nodiscard]] Result<Loaded> load(const Reader& read);

struct EditResult {
    std::vector<json::ValidationError> errors;
    json::Value current;
    json::Object previous;
};
[[nodiscard]] EditResult apply_edits(json::Object& entries, const json::Value& edits);
[[nodiscard]] json::Array reverse_edits(const json::Object& entries, const json::Object& previous);

struct Query {
    std::vector<std::string> ids{}; // NOLINT(readability-redundant-member-init)
    std::string kind{};             // NOLINT(readability-redundant-member-init)
    std::string text{};             // NOLINT(readability-redundant-member-init)
    std::string linked{};           // NOLINT(readability-redundant-member-init)
    bool full = false;
};
[[nodiscard]] json::Array query(const json::Object& entries, const Query& query);

struct CheckResult {
    std::vector<FileError> errors;
    std::vector<FileError> warnings;
};
[[nodiscard]] CheckResult check(const json::Object& entries,
                                const std::function<bool(std::string_view path)>& exists);

struct StoryRefId {
    std::string id;
    std::string path;
};
[[nodiscard]] std::vector<StoryRefId> story_refs(const json::Value& document);
void check_story_refs(const json::Object& entries, std::string_view file,
                      const json::Value& document, std::vector<FileError>& errors);

struct Texture {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
};
void check_textures(const json::Object& entries, const std::vector<std::string>& textures,
                    const std::function<std::optional<Texture>(std::string_view path)>& load,
                    std::vector<FileError>& errors);

struct ModelImageSize {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};
struct ModelFacts {
    std::size_t triangles = 0;
    std::vector<ModelImageSize> images;
    std::optional<float> texel_density;
};
void check_models(const json::Object& entries, const std::vector<std::string>& models,
                  const std::function<std::optional<ModelFacts>(std::string_view path)>& load,
                  std::vector<FileError>& errors);

struct BudgetLimit {
    std::string id;
    std::int64_t most = 0;
};
[[nodiscard]] std::optional<BudgetLimit> budget_for(const json::Object& entries,
                                                    std::string_view path, std::string_view field);

struct Accepted {
    std::string path;
    std::string description;
    std::string reason;
    std::optional<Texture> image;
    std::size_t triangles = 0;
};
[[nodiscard]] json::Array style_edits(const json::Object& entries,
                                      const std::vector<Accepted>& accepted);

void check_music(const json::Object& entries, const std::vector<std::string>& scenes,
                 std::vector<FileError>& warnings);

struct Brief {
    json::Array entries;
    json::Array related;
};
[[nodiscard]] Brief brief(const json::Object& entries, const std::vector<std::string>& ids,
                          const std::vector<std::string>& paths);

[[nodiscard]] json::Object changes_since(std::string_view journal, std::size_t seq);

[[nodiscard]] std::string journal_line(std::string_view by, std::string_view why,
                                       const json::Object& changes, std::int64_t unix_seconds);
[[nodiscard]] std::size_t journal_length(std::string_view journal);
[[nodiscard]] std::string format_time(std::int64_t unix_seconds);

}
