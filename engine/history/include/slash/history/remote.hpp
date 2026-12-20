#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/store.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::history {

inline constexpr std::size_t kMaxLinesPerRequest = 500;
inline constexpr std::size_t kDefaultLinesPerRequest = 200;
inline constexpr std::size_t kMaxObjectsPerRequest = 512;
inline constexpr std::size_t kMaxObjectBytes = std::size_t{64} * 1024 * 1024;
inline constexpr std::size_t kMaxRawObjectBatchBytes = std::size_t{48} * 1024 * 1024;
inline constexpr std::size_t kMaxRequestBodyBytes = std::size_t{96} * 1024 * 1024;
inline constexpr std::size_t kMaxWriterComponentBytes = 128;

struct SyncOptions {
    bool push = true;
    bool pull = true;
    std::optional<Writer> own_writer;
    std::string pull_lock_path;
};

struct SyncReport {
    std::int64_t pushed_lines = 0;
    std::int64_t pushed_objects = 0;
    std::int64_t pulled_lines = 0;
    std::int64_t pulled_objects = 0;
    std::string remote;
};

struct RemoteLines {
    std::string writer;
    std::int64_t after = 0;
    std::vector<json::Value> lines;
    std::int64_t total = 0;
    bool more = false;
};

struct RemotePutResult {
    std::int64_t stored = 0;
    std::int64_t appended = 0;
    std::int64_t total = 0;
};

struct HttpReply {
    int status = 0;
    std::string body;
};

struct HttpCall {
    std::string method;
    std::string url;
    std::string body;
    std::string bearer_token;
    int timeout_seconds = 30;
};

using HttpTransport = std::function<Result<HttpReply>(const HttpCall&)>;

struct RemoteOptions {
    std::string project_root;
    std::string local_store_dir;
    bool allow_network = true;
    std::string token_override;
    int timeout_seconds = 30;
    int max_retries = 2;
    HttpTransport transport;
};

class Remote {
public:
    virtual ~Remote() = default;

    [[nodiscard]] virtual const std::string& where() const = 0;
    [[nodiscard]] virtual Result<std::map<std::string, std::int64_t>> heads() = 0;
    [[nodiscard]] virtual Result<RemoteLines> lines(std::string_view writer, std::int64_t after,
                                                    std::size_t limit) = 0;
    [[nodiscard]] virtual Result<std::vector<std::string>>
    missing(std::span<const std::string> hashes) = 0;
    [[nodiscard]] virtual Result<RemotePutResult>
    put(std::string_view writer, const std::vector<json::Value>& lines,
        const std::map<std::string, std::string>& objects,
        std::optional<std::int64_t> expected_after = std::nullopt) = 0;
    [[nodiscard]] virtual Result<std::string> object(std::string_view hash) = 0;
};

[[nodiscard]] bool is_valid_writer_component(std::string_view part);
[[nodiscard]] std::optional<Writer> parse_writer_key(std::string_view key);
[[nodiscard]] bool is_valid_object_hash(std::string_view hash);

[[nodiscard]] Result<std::unique_ptr<Remote>>
open_folder_remote(const std::string& dir, const std::string& local_store_dir = {});

[[nodiscard]] Result<json::Value> answer_history_request(Store& store, std::string_view op,
                                                         const json::Value& body);

[[nodiscard]] Result<std::unique_ptr<Remote>> open_remote(const Settings& settings,
                                                          const RemoteOptions& options = {});

[[nodiscard]] std::vector<std::string> collect_referenced_hashes(const json::Value& line);

[[nodiscard]] Result<SyncReport> sync_with_remote(Store& store, Remote& remote,
                                                  const SyncOptions& options = {});

}
