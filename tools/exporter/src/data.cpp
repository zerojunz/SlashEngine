#include "slash/exporter/data.hpp"

#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"

#include <atomic>
#include <chrono>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <process.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace slash::exporter::detail {

extern const unsigned char kDataManifest[];
extern const std::size_t kDataManifest_size;

}

namespace slash::exporter {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view kMarker = ".slash-installed";

std::mutex& data_publish_mutex() {
    static std::mutex mutex;
    return mutex;
}

class DataPublishLock {
public:
    DataPublishLock() = default;
    DataPublishLock(const DataPublishLock&) = delete;
    DataPublishLock& operator=(const DataPublishLock&) = delete;
    DataPublishLock(DataPublishLock&&) = delete;
    DataPublishLock& operator=(DataPublishLock&&) = delete;

    ~DataPublishLock() { release(); }

    Result<void> acquire(const fs::path& lock_path) {
        in_proc_ = std::unique_lock<std::mutex>(data_publish_mutex());
#ifdef _WIN32
        handle_ = CreateFileW(lock_path.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) {
            in_proc_.unlock();
            return make_error(ErrorCode::PlatformFailure,
                              "could not open lock file " + lock_path.string());
        }
        OVERLAPPED ov{};
        if (LockFileEx(handle_, LOCKFILE_EXCLUSIVE_LOCK, 0, MAXDWORD, MAXDWORD, &ov) == 0) {
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
            in_proc_.unlock();
            return make_error(ErrorCode::PlatformFailure,
                              "could not lock file " + lock_path.string());
        }
#else
        fd_ = ::open(lock_path.c_str(), O_CREAT | O_RDWR, 0600);
        if (fd_ < 0) {
            in_proc_.unlock();
            return make_error(ErrorCode::PlatformFailure,
                              "could not open lock file " + lock_path.string());
        }
        while (::flock(fd_, LOCK_EX) != 0) {
            if (errno != EINTR) {
                ::close(fd_);
                fd_ = -1;
                in_proc_.unlock();
                return make_error(ErrorCode::PlatformFailure,
                                  "could not lock file " + lock_path.string());
            }
        }
#endif
        return {};
    }

    void release() {
#ifdef _WIN32
        if (handle_ != INVALID_HANDLE_VALUE) {
            OVERLAPPED ov{};
            UnlockFileEx(handle_, 0, MAXDWORD, MAXDWORD, &ov);
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
#else
        if (fd_ >= 0) {
            ::flock(fd_, LOCK_UN);
            ::close(fd_);
            fd_ = -1;
        }
#endif
        if (in_proc_.owns_lock()) {
            in_proc_.unlock();
        }
    }

private:
    std::unique_lock<std::mutex> in_proc_;
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
#else
    int fd_ = -1;
#endif
};

std::string trim_ascii(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' ||
                             text.front() == '\n')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' ||
                             text.back() == '\n')) {
        text.remove_suffix(1);
    }
    return std::string(text);
}

std::string read_text_lf(const fs::path& file, std::string& out_error) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        out_error = "could not open " + file.string();
        return {};
    }
    std::string raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string normalized;
    normalized.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\r' && i + 1 < raw.size() && raw[i + 1] == '\n') {
            continue;
        }
        normalized.push_back(raw[i]);
    }
    return normalized;
}

fs::path default_slash_home_dir() {
    if (const std::string env = platform::environment_variable(std::string(kDataDirVariable));
        !env.empty()) {
        return {env};
    }
#ifdef _WIN32
    if (const std::string home = platform::environment_variable("USERPROFILE"); !home.empty()) {
        return fs::path(home) / ".slash" / "data";
    }
#else
    if (const std::string home = platform::environment_variable("HOME"); !home.empty()) {
        return fs::path(home) / ".slash" / "data";
    }
#endif
    return fs::path(".slash") / "data";
}

std::vector<DataPackage> parse_manifest() {
    std::vector<DataPackage> out;
    const std::string_view text(reinterpret_cast<const char*>(detail::kDataManifest),
                                detail::kDataManifest_size);
    auto parsed = json::parse(text);
    if (!parsed || !parsed.value().is_object()) {
        return out;
    }
    const json::Value* packages = parsed.value().find("packages");
    if (packages == nullptr || !packages->is_array()) {
        return out;
    }
    for (const json::Value& item : packages->as_array()) {
        if (!item.is_object()) {
            continue;
        }
        const auto str = [&](std::string_view key) -> std::string {
            const json::Value* v = item.find(key);
            return v != nullptr && v->is_string() ? v->as_string() : std::string{};
        };
        DataPackage pkg;
        pkg.download.name = str("name");
        pkg.download.version = str("version");
        pkg.download.description = str("description");
        pkg.download.url = str("url");
        pkg.download.sha256 = str("sha256");
        pkg.download.folder = str("folder");
        pkg.license = str("license");
        pkg.license_file = str("license_file");
        pkg.license_sha256 = str("license_sha256");
        pkg.notice = str("notice");
        if (const json::Value* size = item.find("size"); size != nullptr && size->is_number()) {
            pkg.size = static_cast<std::uint64_t>(size->as_double());
        }
        out.push_back(std::move(pkg));
    }
    return out;
}

fs::path resolve_package_root(const fs::path& unpacked, const std::string& license_file) {
    std::error_code ec;
    if (fs::is_regular_file(unpacked / license_file, ec)) {
        return unpacked;
    }
    fs::path single_dir;
    std::size_t dir_count = 0;
    for (const auto& entry : fs::directory_iterator(unpacked, ec)) {
        const std::string fname = entry.path().filename().string();
        if (fname == kMarker || fname == ".slash-toolchain.json") {
            continue;
        }
        if (entry.is_directory(ec)) {
            single_dir = entry.path();
            ++dir_count;
        } else {
            return unpacked;
        }
    }
    if (dir_count == 1 && fs::is_regular_file(single_dir / license_file, ec)) {
        return single_dir;
    }
    return unpacked;
}

std::vector<DataPackage>& test_packages_override() {
    static std::vector<DataPackage> override_list;
    return override_list;
}

fs::path& test_data_dir_override() {
    static fs::path override_dir;
    return override_dir;
}

}

const std::vector<DataPackage>& data_packages() {
    if (!test_packages_override().empty()) {
        return test_packages_override();
    }
    static const std::vector<DataPackage> kPackages = parse_manifest();
    return kPackages;
}

void set_data_packages_for_test(std::vector<DataPackage> packages) {
    test_packages_override() = std::move(packages);
}

fs::path data_dir() {
    if (!test_data_dir_override().empty()) {
        return test_data_dir_override();
    }
    return default_slash_home_dir();
}

void set_data_dir_for_test(fs::path dir) {
    test_data_dir_override() = std::move(dir);
}

std::optional<fs::path> installed_data(const DataPackage& package, const fs::path& dir) {
    const std::string folder_name =
        package.download.folder.empty() ? package.download.name : package.download.folder;
    fs::path folder = dir / folder_name;
    const fs::path marker = folder / kMarker;
    std::error_code ec;
    if (!fs::is_regular_file(marker, ec)) {
        return std::nullopt;
    }
    auto text = platform::read_file(marker.string());
    if (!text) {
        return std::nullopt;
    }
    if (trim_ascii(text.value()) != package.download.sha256) {
        return std::nullopt;
    }
    return folder;
}

Result<fs::path> install_data(const DataPackage& package, const fs::path& dir, const fs::path& log,
                              bool force) {
    if (!force) {
        if (auto existing = installed_data(package, dir)) {
            return *existing;
        }
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not create data directory " + dir.string() + ": " + ec.message());
    }
    const std::string folder_name =
        package.download.folder.empty() ? package.download.name : package.download.folder;
    const fs::path target = fs::absolute(dir / folder_name, ec);
    static std::atomic<std::uint64_t> data_stage_counter{0};
    const auto make_tag = [&]() {
        const std::uint64_t stage_id = data_stage_counter.fetch_add(1, std::memory_order_relaxed);
        const std::size_t tid = std::hash<std::thread::id>{}(std::this_thread::get_id());
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
#ifdef _WIN32
        const auto pid = static_cast<std::uint64_t>(_getpid());
#else
        const auto pid = static_cast<std::uint64_t>(getpid());
#endif
        return std::to_string(pid) + "-" + std::to_string(now) + "-" + std::to_string(tid) + "-" +
               std::to_string(stage_id);
    };
    fs::path partial;
    bool acquired = false;
    for (int attempt = 0; attempt < 64; ++attempt) {
        partial = fs::absolute(dir / (".partial-" + package.download.name + "-" + make_tag()), ec);
        std::error_code mk_ec;
        if (fs::create_directory(partial, mk_ec)) {
            acquired = true;
            break;
        }
        if (mk_ec && mk_ec != std::errc::file_exists) {
            return make_error(ErrorCode::PlatformFailure, "could not create staging directory " +
                                                              partial.string() + ": " +
                                                              mk_ec.message());
        }
    }
    if (!acquired) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not exclusively acquire staging directory in " + dir.string());
    }
    const auto clean_up = [&] {
        std::error_code ignored;
        fs::remove_all(partial, ignored);
    };

    Toolchain staged = package.download;
    staged.folder.clear();
    auto unpacked = install_toolchain(staged, partial, log.string());
    if (!unpacked) {
        clean_up();
        return unpacked.error();
    }

    const fs::path root = resolve_package_root(unpacked.value(), package.license_file);
    const fs::path license_path = root / package.license_file;
    if (!fs::is_regular_file(license_path, ec)) {
        clean_up();
        return make_error(ErrorCode::InvalidArgument, "the " + package.download.name +
                                                          " package is missing license file " +
                                                          package.license_file);
    }
    std::string read_err;
    const std::string license_text = read_text_lf(license_path, read_err);
    if (!read_err.empty()) {
        clean_up();
        return make_error(ErrorCode::PlatformFailure, read_err);
    }
    const std::string actual_license_sha = slash::sha256_hex(license_text);
    if (actual_license_sha != package.license_sha256) {
        clean_up();
        return make_error(ErrorCode::InvalidArgument,
                          "the " + package.download.name + " license file " + package.license_file +
                              " has SHA-256 " + actual_license_sha + ", not the pinned " +
                              package.license_sha256);
    }

    if (auto written = platform::write_file((root / kMarker).string(), package.download.sha256);
        !written) {
        clean_up();
        return written.error();
    }

    DataPublishLock pub_lock;
    if (const auto lk = pub_lock.acquire(dir / (".lock-" + folder_name)); !lk) {
        clean_up();
        return lk.error();
    }
    if (!force) {
        if (auto winner = installed_data(package, dir)) {
            clean_up();
            return *winner;
        }
    }

    std::error_code direct_ec;
    fs::rename(root, target, direct_ec);
    if (!direct_ec) {
        clean_up();
        return target;
    }
    std::error_code exists_ec;
    if (!fs::exists(target, exists_ec)) {
        clean_up();
        return make_error(ErrorCode::PlatformFailure, "could not move " + package.download.name +
                                                          " into " + target.string() + ": " +
                                                          direct_ec.message());
    }
    const fs::path backup =
        fs::absolute(dir / (".backup-" + package.download.name + "-" + make_tag()), ec);
    std::error_code mv_ec;
    fs::rename(target, backup, mv_ec);
    if (mv_ec) {
        clean_up();
        return make_error(ErrorCode::PlatformFailure,
                          "could not replace " + target.string() + ": " + mv_ec.message());
    }
    std::error_code pub_ec;
    fs::rename(root, target, pub_ec);
    if (pub_ec) {
        std::error_code restore_ec;
        fs::rename(backup, target, restore_ec);
        clean_up();
        std::string msg = "could not move " + package.download.name + " into " + target.string() +
                          ": " + pub_ec.message();
        if (restore_ec) {
            msg += "; also failed to restore previous directory from " + backup.string() + ": " +
                   restore_ec.message();
        }
        return make_error(ErrorCode::PlatformFailure, msg);
    }
    std::error_code rm_ec;
    fs::remove_all(backup, rm_ec);
    clean_up();
    return target;
}

}
