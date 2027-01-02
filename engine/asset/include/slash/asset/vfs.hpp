#pragma once

#include "slash/asset/assets.hpp"
#include "slash/asset/pak.hpp"
#include "slash/core/result.hpp"

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::asset {

class Vfs {
public:
    struct MountInfo {
        std::string name;
        std::string prefix;
        int priority = 0;
        std::uint64_t order = 0;
        std::size_t source_bytes = 0;
    };

    Vfs();

    void mount(FileSource source, int priority = 0, std::string name = {}, std::string prefix = {});
    void mount_folder(std::string folder, int priority = 0, std::string name = {},
                      std::string prefix = {});
    Result<void> mount_pak(std::string_view pak_path, int priority = 10,
                           const PakOpenOptions& options = {}, std::string prefix = {});
    void mount_pak(const std::shared_ptr<const PakReader>& pak, int priority = 10,
                   std::string name = {}, std::string prefix = {});

    bool unmount(std::string_view name);
    void clear();

    [[nodiscard]] std::vector<MountInfo> mounts() const;
    [[nodiscard]] bool exists(std::string_view path) const;
    [[nodiscard]] Result<std::string> read(std::string_view path) const;
    [[nodiscard]] std::optional<platform::FileStamp> stamp(std::string_view path) const;
    [[nodiscard]] Result<std::unique_ptr<platform::ReadStream>>
    open_stream(std::string_view path) const;
    [[nodiscard]] FileSource file_source() const;

    [[nodiscard]] static FileSource mount_data_directory(std::string data_dir,
                                                         const PakOpenOptions& options = {});

private:
    struct MountEntry {
        std::string name;
        std::string prefix;
        int priority = 0;
        std::uint64_t order = 0;
        FileSource source;
    };

    struct State {
        mutable std::mutex mutex;
        std::vector<MountEntry> mounts;
        std::uint64_t next_order = 1;
    };

    static std::optional<std::string_view> strip_prefix(std::string_view path,
                                                        std::string_view prefix) noexcept;
    static std::vector<MountEntry> snapshot_sorted(const State& state);
    static Result<std::string> read_state(const State& state, std::string_view path);
    static std::optional<platform::FileStamp> stamp_state(const State& state,
                                                          std::string_view path);
    static Result<std::unique_ptr<platform::ReadStream>> open_stream_state(const State& state,
                                                                           std::string_view path);

    std::shared_ptr<State> state_;
};

}
