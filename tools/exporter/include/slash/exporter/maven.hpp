#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace slash::exporter {

inline constexpr std::array<std::string_view, 2> kDefaultMavenRepositories{
    "https://dl.google.com/dl/android/maven2", "https://repo.maven.apache.org/maven2"};

struct MavenCoordinate {
    std::string group;
    std::string artifact;
    std::string version;
    std::string classifier;
    std::string type;

    [[nodiscard]] std::string module() const;
    [[nodiscard]] std::string id() const;
};

[[nodiscard]] Result<MavenCoordinate> parse_maven_coordinate(std::string_view text);

[[nodiscard]] int compare_maven_versions(std::string_view a, std::string_view b);

[[nodiscard]] bool is_maven_range(std::string_view version);

[[nodiscard]] bool in_maven_range(std::string_view version, std::string_view range);

struct MavenArtifact {
    std::string id;
    std::string type;
    std::string url;
    std::string sha256;
};

struct MavenLock {
    std::vector<std::string> dependencies;
    std::vector<std::string> repositories;
    std::vector<MavenArtifact> artifacts;
};

struct MavenOptions {
    std::vector<std::string> repositories;
    std::filesystem::path cache;
    std::string log_path;
};

[[nodiscard]] std::vector<std::string> maven_repositories(const std::vector<std::string>& listed);

[[nodiscard]] Result<MavenLock> resolve_maven(const std::vector<std::string>& dependencies,
                                              const MavenOptions& options);

[[nodiscard]] std::vector<MavenArtifact>
merge_maven_artifacts(const std::vector<std::vector<MavenArtifact>>& graphs);

[[nodiscard]] std::filesystem::path maven_artifact_path(const MavenArtifact& artifact,
                                                        const std::filesystem::path& cache);

[[nodiscard]] Result<std::filesystem::path> fetch_maven_artifact(const MavenArtifact& artifact,
                                                                 const std::filesystem::path& cache,
                                                                 const std::string& log_path = {});

[[nodiscard]] json::Value maven_lock_json(const MavenLock& lock);
[[nodiscard]] Result<MavenLock> parse_maven_lock(const json::Value& value);

}
