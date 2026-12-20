#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace slash::history {

using Clock = std::function<std::int64_t()>;

struct Writer {
    std::string machine;
    std::string session;
    [[nodiscard]] std::string key() const;
    bool operator==(const Writer&) const = default;
};

struct ChangeLog;

class Store {
public:
    struct Stats {
        std::uint64_t lines_parsed = 0;
        std::uint64_t bytes_read = 0;
        std::uint64_t files_stated = 0;
        std::uint64_t folders_stated = 0;
        std::uint64_t folders_listed = 0;
        std::uint64_t manifests_parsed = 0;
    };
    struct LoggedWriter {
        Writer writer;
        std::uint64_t epoch = 0;
        std::size_t start = 0;
        std::vector<json::Value> lines;
    };
    struct Logs {
        std::uint64_t version = 0;
        std::vector<LoggedWriter> writers;
    };

    Store(Store&& other) noexcept;
    Store& operator=(Store&& other) noexcept;
    Store(const Store& other);
    Store& operator=(const Store& other);
    ~Store();

    [[nodiscard]] static Result<Store> open(std::string dir);
    [[nodiscard]] Result<std::string> put(std::string_view bytes);
    [[nodiscard]] Result<std::string> get(std::string_view hash) const;
    [[nodiscard]] bool has(std::string_view hash) const;
    [[nodiscard]] Result<void> append(const Writer& writer, const json::Value& line);
    [[nodiscard]] Result<std::vector<json::Value>> read_log(const Writer& writer) const;
    [[nodiscard]] Result<std::optional<std::int64_t>> last_n(const Writer& writer) const;
    [[nodiscard]] Result<std::vector<Writer>> writers() const;
    [[nodiscard]] Result<Logs> logs() const;
    [[nodiscard]] Result<Logs> whole_logs() const;
    [[nodiscard]] std::shared_ptr<const ChangeLog> cached_changes(std::uint64_t version) const;
    [[nodiscard]] std::shared_ptr<ChangeLog> take_changes() const;
    void keep_changes(std::uint64_t version, std::shared_ptr<ChangeLog> changes) const;
    [[nodiscard]] Result<void> put_snapshot(std::string_view id, const json::Value& manifest);
    [[nodiscard]] Result<std::vector<json::Value>> snapshots() const;
    [[nodiscard]] Result<std::size_t> snapshot_count() const;
    [[nodiscard]] bool has_snapshot(std::string_view id) const;
    [[nodiscard]] std::uint64_t bytes() const;
    [[nodiscard]] const std::string& dir() const noexcept;
    [[nodiscard]] Stats stats() const;
    void set_cache_margin(std::int64_t milliseconds);
    void set_cache_lifetime(std::int64_t milliseconds);

private:
    struct Cache;

    explicit Store(std::string dir);
    Cache& cache() const;

    std::string dir_;
    std::set<std::string> clean_logs_;
    mutable std::unique_ptr<Cache> cache_;
};

struct MachineInfo {
    std::string id;
    std::string name;
};

[[nodiscard]] std::string short_machine_name(std::string_view id);
[[nodiscard]] std::string sanitize_machine_name(std::string_view raw);
[[nodiscard]] Result<MachineInfo> machine_info(std::string_view folder);
[[nodiscard]] Result<std::string> machine_id(std::string_view folder);

}
