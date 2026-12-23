#include "slash/platform/file.hpp"

#include "slash/core/text.hpp"
#include "slash/platform/process.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <mach-o/dyld.h>
#elif defined(__linux__) && !defined(__ANDROID__)
#include <climits>
#endif

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace slash::platform {
namespace {

SDL_EnumerationResult SDLCALL collect_name(void* userdata, const char* /*dirname*/,
                                           const char* name) {
    static_cast<std::vector<std::string>*>(userdata)->emplace_back(name);
    return SDL_ENUM_CONTINUE;
}

}

Result<std::string> read_file(std::string_view path) {
    const std::string name(path);
    std::size_t size = 0;
    void* data = SDL_LoadFile(name.c_str(), &size);
    if (data == nullptr) {
        return make_error(ErrorCode::NotFound,
                          "could not read \"" + name + "\": " + SDL_GetError());
    }
    std::string contents(static_cast<const char*>(data), size);
    SDL_free(data);
    return contents;
}

Result<std::string> read_file_tail(std::string_view path, std::size_t max_bytes) {
    const std::string name(path);
    SDL_IOStream* stream = SDL_IOFromFile(name.c_str(), "rb");
    if (stream == nullptr) {
        return make_error(ErrorCode::NotFound,
                          "could not read \"" + name + "\": " + SDL_GetError());
    }
    const Sint64 size = SDL_GetIOSize(stream);
    if (size < 0) {
        std::string message = "could not read \"" + name + "\": " + SDL_GetError();
        SDL_CloseIO(stream);
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    const auto take = static_cast<std::size_t>(
        std::min<std::uint64_t>(static_cast<std::uint64_t>(size), max_bytes));
    std::string tail(take, '\0');
    std::size_t done = 0;
    if (take > 0 && SDL_SeekIO(stream, size - static_cast<Sint64>(take), SDL_IO_SEEK_SET) >= 0) {
        while (done < take) {
            const std::size_t read = SDL_ReadIO(stream, tail.data() + done, take - done);
            if (read == 0) {
                break;
            }
            done += read;
        }
    }
    const bool whole = done == take;
    std::string message =
        whole ? std::string() : "could not read \"" + name + "\": " + SDL_GetError();
    SDL_CloseIO(stream);
    if (!whole) {
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    return tail;
}

Result<std::string> read_file_from(std::string_view path, std::uint64_t offset) {
    const std::string name(path);
    SDL_IOStream* stream = SDL_IOFromFile(name.c_str(), "rb");
    if (stream == nullptr) {
        return make_error(ErrorCode::NotFound,
                          "could not read \"" + name + "\": " + SDL_GetError());
    }
    const Sint64 size = SDL_GetIOSize(stream);
    if (size < 0) {
        std::string message = "could not read \"" + name + "\": " + SDL_GetError();
        SDL_CloseIO(stream);
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    if (offset >= static_cast<std::uint64_t>(size)) {
        SDL_CloseIO(stream);
        return std::string();
    }
    const auto take = static_cast<std::size_t>(static_cast<std::uint64_t>(size) - offset);
    std::string bytes(take, '\0');
    std::size_t done = 0;
    const bool sought = SDL_SeekIO(stream, static_cast<Sint64>(offset), SDL_IO_SEEK_SET) >= 0;
    while (sought && done < take) {
        const std::size_t read = SDL_ReadIO(stream, bytes.data() + done, take - done);
        if (read == 0) {
            break;
        }
        done += read;
    }
    const bool failed = !sought || (done < take && SDL_GetIOStatus(stream) == SDL_IO_STATUS_ERROR);
    std::string message = failed ? "could not read \"" + name + "\": " + SDL_GetError() : "";
    SDL_CloseIO(stream);
    if (failed) {
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    bytes.resize(done);
    return bytes;
}

ReadStream::~ReadStream() {
    close();
}

ReadStream::ReadStream(ReadStream&& other) noexcept
    : stream_(other.stream_), size_(other.size_), pos_(other.pos_), eof_(other.eof_),
      owned_(std::move(other.owned_)) {
    other.stream_ = nullptr;
    other.size_ = -1;
    other.pos_ = 0;
    other.eof_ = false;
}

ReadStream& ReadStream::operator=(ReadStream&& other) noexcept {
    if (this != &other) {
        close();
        stream_ = other.stream_;
        size_ = other.size_;
        pos_ = other.pos_;
        eof_ = other.eof_;
        owned_ = std::move(other.owned_);
        other.stream_ = nullptr;
        other.size_ = -1;
        other.pos_ = 0;
        other.eof_ = false;
    }
    return *this;
}

Result<ReadStream> ReadStream::open(std::string_view path) {
    const std::string name(path);
#if defined(_WIN32)
    if (name.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not convert \"" + name + "\" to a wide path: path too long");
    }
    const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.c_str(),
                                           static_cast<int>(name.size()), nullptr, 0);
    if (needed <= 0) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not convert \"" + name + "\" to a wide path: " +
                              std::system_category().message(static_cast<int>(GetLastError())));
    }
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.c_str(),
                                            static_cast<int>(name.size()), wide.data(), needed);
    if (written != needed) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not convert \"" + name + "\" to a wide path: " +
                              std::system_category().message(static_cast<int>(GetLastError())));
    }
    const HANDLE raw_handle = CreateFileW(wide.c_str(), GENERIC_READ,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                          nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (raw_handle == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        const ErrorCode code = (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
                                   ? ErrorCode::NotFound
                                   : ErrorCode::PlatformFailure;
        return make_error(code, "could not open \"" + name +
                                    "\": " + std::system_category().message(static_cast<int>(err)));
    }
    struct HandleGuard {
        HANDLE handle = INVALID_HANDLE_VALUE;
        explicit HandleGuard(HANDLE h) noexcept : handle(h) {}
        ~HandleGuard() noexcept {
            if (handle != INVALID_HANDLE_VALUE) {
                CloseHandle(handle);
            }
        }
        HANDLE release() noexcept {
            const HANDLE h = handle;
            handle = INVALID_HANDLE_VALUE;
            return h;
        }
        HandleGuard(const HandleGuard&) = delete;
        HandleGuard& operator=(const HandleGuard&) = delete;
        HandleGuard(HandleGuard&&) = delete;
        HandleGuard& operator=(HandleGuard&&) = delete;
    } guard(raw_handle);
    LARGE_INTEGER file_size{};
    if (!GetFileSizeEx(guard.handle, &file_size) || file_size.QuadPart < 0) {
        const DWORD err = GetLastError();
        return make_error(ErrorCode::PlatformFailure,
                          "could not stat \"" + name +
                              "\": " + std::system_category().message(static_cast<int>(err)));
    }
    struct Win32ReadContext {
        HANDLE handle = INVALID_HANDLE_VALUE;
    };
    auto ctx = std::make_unique<Win32ReadContext>(Win32ReadContext{.handle = guard.handle});
    SDL_IOStreamInterface iface;
    SDL_INIT_INTERFACE(&iface);
    iface.size = [](void* userdata) -> Sint64 {
        auto* c = static_cast<Win32ReadContext*>(userdata);
        LARGE_INTEGER sz{};
        if (c == nullptr || !GetFileSizeEx(c->handle, &sz)) {
            const DWORD err = GetLastError();
            SDL_SetError("Win32 GetFileSizeEx failed: %s",
                         std::system_category().message(static_cast<int>(err)).c_str());
            return -1;
        }
        return static_cast<Sint64>(sz.QuadPart);
    };
    iface.seek = [](void* userdata, Sint64 offset, SDL_IOWhence whence) -> Sint64 {
        auto* c = static_cast<Win32ReadContext*>(userdata);
        if (c == nullptr) {
            SDL_SetError("Win32 seek on null context");
            return -1;
        }
        DWORD method = FILE_BEGIN;
        if (whence == SDL_IO_SEEK_CUR) {
            method = FILE_CURRENT;
        } else if (whence == SDL_IO_SEEK_END) {
            method = FILE_END;
        }
        LARGE_INTEGER dist{};
        dist.QuadPart = offset;
        LARGE_INTEGER next{};
        if (!SetFilePointerEx(c->handle, dist, &next, method)) {
            const DWORD err = GetLastError();
            SDL_SetError("Win32 SetFilePointerEx failed: %s",
                         std::system_category().message(static_cast<int>(err)).c_str());
            return -1;
        }
        return static_cast<Sint64>(next.QuadPart);
    };
    iface.read = [](void* userdata, void* ptr, size_t size, SDL_IOStatus* status) -> size_t {
        auto* c = static_cast<Win32ReadContext*>(userdata);
        if (c == nullptr) {
            if (status != nullptr) {
                *status = SDL_IO_STATUS_ERROR;
            }
            SDL_SetError("Win32 read on null context");
            return 0;
        }
        std::byte* dst = static_cast<std::byte*>(ptr);
        size_t total = 0;
        while (total < size) {
            const DWORD want = static_cast<DWORD>(
                std::min<size_t>(size - total, std::numeric_limits<DWORD>::max()));
            DWORD got = 0;
            if (!ReadFile(c->handle, dst + total, want, &got, nullptr)) {
                const DWORD err = GetLastError();
                SDL_SetError("Win32 ReadFile failed: %s",
                             std::system_category().message(static_cast<int>(err)).c_str());
                if (status != nullptr) {
                    *status = SDL_IO_STATUS_ERROR;
                }
                return total;
            }
            total += got;
            if (got < want) {
                if (status != nullptr) {
                    *status = SDL_IO_STATUS_EOF;
                }
                return total;
            }
        }
        if (status != nullptr) {
            *status = SDL_IO_STATUS_READY;
        }
        return total;
    };
    iface.close = [](void* userdata) -> bool {
        auto* c = static_cast<Win32ReadContext*>(userdata);
        if (c == nullptr) {
            return true;
        }
        const bool ok = CloseHandle(c->handle) != 0;
        if (!ok) {
            const DWORD err = GetLastError();
            SDL_SetError("Win32 CloseHandle failed: %s",
                         std::system_category().message(static_cast<int>(err)).c_str());
        }
        delete c;
        return ok;
    };
    SDL_IOStream* stream = SDL_OpenIO(&iface, ctx.get());
    if (stream == nullptr) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not open \"" + name + "\": " + SDL_GetError());
    }
    guard.release();
    ctx.release();
    return ReadStream(stream, static_cast<std::int64_t>(file_size.QuadPart));
#else
    SDL_IOStream* stream = SDL_IOFromFile(name.c_str(), "rb");
    if (stream == nullptr) {
        return make_error(ErrorCode::NotFound,
                          "could not open \"" + name + "\": " + SDL_GetError());
    }
    const Sint64 size = SDL_GetIOSize(stream);
    if (size < 0) {
        std::string message = "could not stat \"" + name + "\": " + SDL_GetError();
        SDL_CloseIO(stream);
        return make_error(ErrorCode::PlatformFailure, std::move(message));
    }
    return ReadStream(stream, static_cast<std::int64_t>(size));
#endif
}

Result<ReadStream> ReadStream::open_memory(std::string bytes) {
    auto owned = std::make_unique<std::string>(std::move(bytes));
    SDL_IOStream* stream = SDL_IOFromConstMem(owned->data(), owned->size());
    if (stream == nullptr) {
        return make_error(ErrorCode::PlatformFailure,
                          std::string("could not open memory stream: ") + SDL_GetError());
    }
    const auto size = static_cast<std::int64_t>(owned->size());
    return ReadStream(stream, size, std::move(owned));
}

Result<ReadStream> ReadStream::open_custom(std::int64_t size, CustomCallbacks callbacks) {
    if (size < 0 || !callbacks.read) {
        return make_error(ErrorCode::InvalidArgument, "invalid custom read stream");
    }
    struct CustomCtx {
        std::int64_t total_size = 0;
        std::int64_t pos = 0;
        CustomCallbacks cb;
    };
    auto ctx = std::make_unique<CustomCtx>(
        CustomCtx{.total_size = size, .pos = 0, .cb = std::move(callbacks)});
    SDL_IOStreamInterface iface{};
    SDL_INIT_INTERFACE(&iface);
    iface.size = [](void* userdata) -> Sint64 {
        return static_cast<CustomCtx*>(userdata)->total_size;
    };
    iface.seek = [](void* userdata, Sint64 offset, SDL_IOWhence whence) -> Sint64 {
        auto* c = static_cast<CustomCtx*>(userdata);
        std::int64_t base = 0;
        if (whence == SDL_IO_SEEK_CUR) {
            base = c->pos;
        } else if (whence == SDL_IO_SEEK_END) {
            base = c->total_size;
        }
        const std::int64_t target = base + static_cast<std::int64_t>(offset);
        if (target < 0 || target > c->total_size) {
            return -1;
        }
        c->pos = target;
        return static_cast<Sint64>(c->pos);
    };
    iface.read = [](void* userdata, void* ptr, std::size_t bytes,
                    SDL_IOStatus* status) -> std::size_t {
        auto* c = static_cast<CustomCtx*>(userdata);
        bool err = false;
        const std::size_t got =
            c->cb.read(static_cast<std::uint64_t>(c->pos),
                       std::span<std::byte>(static_cast<std::byte*>(ptr), bytes), err);
        c->pos += static_cast<std::int64_t>(got);
        if (err && status != nullptr) {
            *status = SDL_IO_STATUS_ERROR;
        } else if (got == 0 && c->pos >= c->total_size && status != nullptr) {
            *status = SDL_IO_STATUS_EOF;
        }
        return got;
    };
    iface.close = [](void* userdata) -> bool {
        delete static_cast<CustomCtx*>(userdata);
        return true;
    };
    SDL_IOStream* stream = SDL_OpenIO(&iface, ctx.get());
    if (stream == nullptr) {
        return make_error(ErrorCode::PlatformFailure,
                          std::string("could not open custom stream: ") + SDL_GetError());
    }
    CustomCtx* const raw = ctx.release();
    static_cast<void>(raw);
    return ReadStream(stream, size);
}

std::size_t ReadStream::read(std::span<std::byte> out) {
    if (stream_ == nullptr || out.empty()) {
        return 0;
    }
    auto* io = static_cast<SDL_IOStream*>(stream_);
    std::size_t done = 0;
    while (done < out.size()) {
        const std::size_t got = SDL_ReadIO(io, out.data() + done, out.size() - done);
        if (got == 0) {
            if (SDL_GetIOStatus(io) == SDL_IO_STATUS_EOF ||
                (size_ >= 0 && pos_ + static_cast<std::int64_t>(done) >= size_)) {
                eof_ = true;
            }
            break;
        }
        done += got;
    }
    pos_ += static_cast<std::int64_t>(done);
    return done;
}

bool ReadStream::seek(std::int64_t offset, SeekOrigin origin) {
    if (stream_ == nullptr || size_ < 0) {
        return false;
    }
    std::int64_t base = 0;
    switch (origin) {
    case SeekOrigin::Start:
        base = 0;
        break;
    case SeekOrigin::Current:
        base = pos_;
        break;
    case SeekOrigin::End:
        base = size_;
        break;
    }
    constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
    if ((offset > 0 && base > kMax - offset) || (offset < 0 && base < kMin - offset)) {
        return false;
    }
    const std::int64_t target = base + offset;
    if (target < 0 || target > size_) {
        return false;
    }
    if (SDL_SeekIO(static_cast<SDL_IOStream*>(stream_), static_cast<Sint64>(target),
                   SDL_IO_SEEK_SET) < 0) {
        return false;
    }
    pos_ = target;
    eof_ = false;
    return true;
}

std::int64_t ReadStream::tell() const {
    if (stream_ == nullptr) {
        return -1;
    }
    return pos_;
}

bool ReadStream::eof() const {
    if (stream_ == nullptr) {
        return true;
    }
    return eof_;
}

bool ReadStream::ok() const {
    if (stream_ == nullptr) {
        return false;
    }
    return SDL_GetIOStatus(static_cast<SDL_IOStream*>(stream_)) != SDL_IO_STATUS_ERROR;
}

void ReadStream::close() noexcept {
    if (stream_ != nullptr) {
        SDL_CloseIO(static_cast<SDL_IOStream*>(stream_));
        stream_ = nullptr;
    }
    size_ = -1;
    pos_ = 0;
    eof_ = false;
    owned_.reset();
}

Result<std::string> read_file_in(std::string_view folder, std::string_view path) {
    if (!reserved_device_name(path).empty()) {
        return reserved_device_error(path);
    }
    std::string full(folder);
    if (full.empty() || full == ".") {
        full = path;
    } else {
        if (full.back() != '/' && full.back() != '\\') {
            full += '/';
        }
        full += path;
    }
    auto text = read_file(full);
    if (text || exists(full)) {
        return text;
    }
    std::string message = "no such file";
    const std::size_t name = path.rfind('/') == std::string_view::npos ? 0 : path.rfind('/') + 1;
    const std::size_t dot = path.find('.', name);
    const std::string_view suffix = dot == std::string_view::npos ? "" : path.substr(dot);
    auto files = list_files(folder.empty() ? "." : folder,
                            [](std::string_view subfolder) { return subfolder != "build/"; });
    if (files) {
        std::vector<std::string_view> candidates;
        for (const std::string& file : files.value()) {
            if (file.ends_with(suffix)) {
                candidates.emplace_back(file);
            }
        }
        if (const std::string_view hint = closest_match(path, candidates); !hint.empty()) {
            message += "; did you mean \"" + std::string(hint) + "\"?";
        }
    }
    return make_error(ErrorCode::NotFound, std::move(message));
}

std::string_view reserved_device_name(std::string_view path) {
    std::size_t start = 0;
    while (start < path.size()) {
        std::size_t end = path.find_first_of("/\\", start);
        if (end == std::string_view::npos) {
            end = path.size();
        }
        const std::string_view part = path.substr(start, end - start);
        const std::string_view stem = part.substr(0, part.find('.'));
        std::string lower(stem);
        std::ranges::transform(lower, lower.begin(), [](char c) {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        });
        const bool numbered = lower.size() == 4 &&
                              (lower.starts_with("com") || lower.starts_with("lpt")) &&
                              lower[3] >= '1' && lower[3] <= '9';
        if (numbered || lower == "con" || lower == "prn" || lower == "aux" || lower == "nul") {
            return stem;
        }
        start = end + 1;
    }
    return {};
}

Error reserved_device_error(std::string_view path) {
    return make_error(ErrorCode::InvalidArgument,
                      "path \"" + std::string(path) + "\" uses \"" +
                          std::string(reserved_device_name(path)) +
                          "\", a name Windows keeps for a device; choose another name");
}

Result<void> write_file(std::string_view path, std::string_view contents) {
    const std::string name(path);
    if (!SDL_SaveFile(name.c_str(), contents.data(), contents.size())) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not write \"" + name + "\": " + SDL_GetError());
    }
    return {};
}

Result<void> append_file(std::string_view path, std::string_view contents) {
    const std::string name(path);
    SDL_IOStream* stream = SDL_IOFromFile(name.c_str(), "ab");
    if (stream == nullptr) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not open \"" + name + "\": " + SDL_GetError());
    }
    const std::size_t wrote = SDL_WriteIO(stream, contents.data(), contents.size());
    const bool closed = SDL_CloseIO(stream);
    if (wrote != contents.size() || !closed) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not write \"" + name + "\": " + SDL_GetError());
    }
    return {};
}

Result<void> write_private_file(std::string_view path, std::string_view contents) {
    const std::string name(path);
    const std::string temporary =
        name + "." + std::to_string(process_id()) + "." + std::to_string(SDL_GetTicksNS()) + ".tmp";
    if (auto made = write_file(temporary, {}); !made) {
        return made;
    }
    std::error_code error;
    std::filesystem::permissions(std::filesystem::path(temporary),
                                 std::filesystem::perms::owner_read |
                                     std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::replace, error);
    if (auto written = write_file(temporary, contents); !written) {
        (void)remove_file(temporary);
        return written;
    }
    if (auto moved = rename_file(temporary, name); !moved) {
        (void)remove_file(temporary);
        return moved;
    }
    return {};
}

Result<void> create_directories(std::string_view path) {
    const std::string name(path);
    if (!SDL_CreateDirectory(name.c_str())) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not create the directory \"" + name + "\": " + SDL_GetError());
    }
    return {};
}

bool exists(std::string_view path) {
    const std::string name(path);
    return SDL_GetPathInfo(name.c_str(), nullptr);
}

Result<void> remove_file(std::string_view path) {
    const std::string name(path);
    if (!SDL_GetPathInfo(name.c_str(), nullptr)) {
        return {};
    }
    if (!SDL_RemovePath(name.c_str())) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not delete \"" + name + "\": " + SDL_GetError());
    }
    return {};
}

Result<void> rename_file(std::string_view from, std::string_view to) {
    const std::string source(from);
    const std::string target(to);
    if (!SDL_RenamePath(source.c_str(), target.c_str())) {
        return make_error(ErrorCode::PlatformFailure, "could not move \"" + source + "\" to \"" +
                                                          target + "\": " + SDL_GetError());
    }
    return {};
}

std::optional<FileStamp> file_stamp(std::string_view path) {
    const std::string name(path);
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(name.c_str(), &info) || info.type != SDL_PATHTYPE_FILE) {
        return std::nullopt;
    }
    return FileStamp{.modified = info.modify_time, .size = info.size};
}

std::optional<std::int64_t> folder_modified(std::string_view path) {
    const std::string name(path);
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(name.c_str(), &info) || info.type != SDL_PATHTYPE_DIRECTORY) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(info.modify_time);
}

Result<FolderListing> list_folder(std::string_view folder) {
    std::string base(folder);
    if (!base.empty() && base.back() != '/' && base.back() != '\\') {
        base += '/';
    }
    std::vector<std::string> names;
    if (!SDL_EnumerateDirectory(base.empty() ? "." : base.c_str(), collect_name, &names)) {
        return make_error(ErrorCode::NotFound,
                          "could not list \"" + base + "\": " + SDL_GetError());
    }
    FolderListing listing;
    for (const std::string& name : names) {
        if (name.starts_with('.')) {
            continue;
        }
        SDL_PathInfo info;
        if (!SDL_GetPathInfo((base + name).c_str(), &info)) {
            continue;
        }
        if (info.type == SDL_PATHTYPE_DIRECTORY) {
            listing.folders.push_back(name);
        } else if (info.type == SDL_PATHTYPE_FILE) {
            listing.files.push_back({.name = name, .size = info.size});
        }
    }
    std::ranges::sort(listing.folders);
    std::ranges::sort(listing.files, {}, &FolderListing::File::name);
    return listing;
}

namespace {

Result<void> create_parent_folder(std::string_view path) {
    const std::size_t separator = path.find_last_of("/\\");
    if (separator == std::string_view::npos || separator == 0) {
        return {};
    }
    return create_directories(path.substr(0, separator));
}

#if defined(__EMSCRIPTEN__)
Result<std::intptr_t> open_for_lock(const std::string& /*name*/) {
    return std::intptr_t{0};
}

Result<bool> lock_handle(std::intptr_t handle, std::string_view /*name*/, bool /*wait*/) {
    (void)handle;
    return true;
}
#elif defined(_WIN32)
Result<std::intptr_t> open_for_lock(const std::string& name) {
    const int needed =
        MultiByteToWideChar(CP_UTF8, 0, name.c_str(), static_cast<int>(name.size()), nullptr, 0);
    if (needed <= 0) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not convert \"" + name + "\" to a wide path: " +
                              std::system_category().message(static_cast<int>(GetLastError())));
    }
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(CP_UTF8, 0, name.c_str(), static_cast<int>(name.size()),
                                            wide.data(), needed);
    if (written != needed) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not convert \"" + name + "\" to a wide path: " +
                              std::system_category().message(static_cast<int>(GetLastError())));
    }
    const HANDLE handle = CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_WRITE,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return make_error(ErrorCode::PlatformFailure,
                          "could not open \"" + name + "\" for locking: " +
                              std::system_category().message(static_cast<int>(GetLastError())));
    }
    return reinterpret_cast<std::intptr_t>(handle);
}

Result<bool> lock_handle(std::intptr_t handle, std::string_view name, bool wait) {
    OVERLAPPED overlapped{};
    DWORD flags = LOCKFILE_EXCLUSIVE_LOCK;
    if (!wait) {
        flags |= LOCKFILE_FAIL_IMMEDIATELY;
    }
    if (!LockFileEx(reinterpret_cast<HANDLE>(handle), flags, 0, MAXDWORD, MAXDWORD, &overlapped)) {
        const DWORD error = GetLastError();
        CloseHandle(reinterpret_cast<HANDLE>(handle));
        if (!wait && error == ERROR_LOCK_VIOLATION) {
            return false;
        }
        return make_error(ErrorCode::PlatformFailure,
                          "could not lock \"" + std::string(name) +
                              "\": " + std::system_category().message(static_cast<int>(error)));
    }
    return true;
}
#else
Result<std::intptr_t> open_for_lock(const std::string& name) {
    const int fd = ::open(name.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) {
        const int error = errno;
        return make_error(ErrorCode::PlatformFailure,
                          "could not open \"" + name +
                              "\" for locking: " + std::generic_category().message(error));
    }
    return static_cast<std::intptr_t>(fd);
}

Result<bool> lock_handle(std::intptr_t handle, std::string_view name, bool wait) {
    const int fd = static_cast<int>(handle);
    int operation = LOCK_EX;
    if (!wait) {
        operation |= LOCK_NB;
    }
    while (::flock(fd, operation) != 0) {
        const int error = errno;
        if (error == EINTR) {
            continue;
        }
        ::close(fd);
        if (!wait && (error == EWOULDBLOCK || error == EAGAIN)) {
            return false;
        }
        return make_error(ErrorCode::PlatformFailure,
                          "could not lock \"" + std::string(name) +
                              "\": " + std::generic_category().message(error));
    }
    return true;
}
#endif

}

FileLock::~FileLock() {
    release();
}

FileLock::FileLock(FileLock&& other) noexcept : handle_(other.handle_) {
    other.handle_ = -1;
}

FileLock& FileLock::operator=(FileLock&& other) noexcept {
    if (this != &other) {
        release();
        handle_ = other.handle_;
        other.handle_ = -1;
    }
    return *this;
}

bool FileLock::held() const noexcept {
    return handle_ != -1;
}

void FileLock::release() noexcept {
    if (handle_ == -1) {
        return;
    }
#if defined(__EMSCRIPTEN__)
#elif defined(_WIN32)
    CloseHandle(reinterpret_cast<HANDLE>(handle_));
#else
    ::close(static_cast<int>(handle_));
#endif
    handle_ = -1;
}

Result<FileLock> lock_file(std::string_view path) {
    if (auto made = create_parent_folder(path); !made) {
        return made.error();
    }
    const std::string name(path);
    auto opened = open_for_lock(name);
    if (!opened) {
        return opened.error();
    }
    auto locked = lock_handle(opened.value(), name, true);
    if (!locked) {
        return locked.error();
    }
    SLASH_ASSERT(locked.value(), "a waiting lock is always granted");
    return FileLock(opened.value());
}

Result<std::optional<FileLock>> try_lock_file(std::string_view path) {
    if (auto made = create_parent_folder(path); !made) {
        return made.error();
    }
    const std::string name(path);
    auto opened = open_for_lock(name);
    if (!opened) {
        return opened.error();
    }
    auto locked = lock_handle(opened.value(), name, false);
    if (!locked) {
        return locked.error();
    }
    if (!locked.value()) {
        return std::optional<FileLock>{std::nullopt};
    }
    return std::optional<FileLock>{FileLock(opened.value())};
}

Result<std::vector<std::string>> list_files(std::string_view folder,
                                            const std::function<bool(std::string_view)>& descend) {
    std::string base(folder);
    if (!base.empty() && base.back() != '/' && base.back() != '\\') {
        base += '/';
    }
    std::vector<std::string> files;
    std::vector<std::string> pending = {""};
    while (!pending.empty()) {
        const std::string relative = std::move(pending.back());
        pending.pop_back();
        const std::string directory = base + relative;
        std::vector<std::string> names;
        if (!SDL_EnumerateDirectory(directory.empty() ? "." : directory.c_str(), collect_name,
                                    &names)) {
            return make_error(ErrorCode::NotFound,
                              "could not list \"" + directory + "\": " + SDL_GetError());
        }
        for (const std::string& name : names) {
            if (name.starts_with('.')) {
                continue;
            }
            const std::string path = relative + name;
            SDL_PathInfo info;
            if (!SDL_GetPathInfo((base + path).c_str(), &info)) {
                continue;
            }
            if (info.type == SDL_PATHTYPE_DIRECTORY) {
                if (std::string sub = path + "/"; descend == nullptr || descend(sub)) {
                    pending.push_back(std::move(sub));
                }
            } else if (info.type == SDL_PATHTYPE_FILE) {
                files.push_back(path);
            }
        }
    }
    std::ranges::sort(files);
    return files;
}

std::string base_path() {
    const char* path = SDL_GetBasePath();
    return path == nullptr ? std::string() : std::string(path);
}

std::string executable_path() {
#if defined(_WIN32)
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length =
            GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            return {};
        }
        if (length < path.size()) {
            path.resize(length);
            break;
        }
        path.resize(path.size() * 2);
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, path.data(), static_cast<int>(path.size()),
                                          nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<std::size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), utf8.data(), bytes,
                        nullptr, nullptr);
    return utf8;
#elif defined(__APPLE__) && TARGET_OS_OSX
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) {
        return {};
    }
    char resolved[PATH_MAX];
    return realpath(path.c_str(), resolved) == nullptr ? std::string() : std::string(resolved);
#elif defined(__linux__) && !defined(__ANDROID__)
    char path[PATH_MAX];
    const ssize_t length = readlink("/proc/self/exe", path, sizeof(path));
    if (length <= 0 || static_cast<std::size_t>(length) >= sizeof(path)) {
        return {};
    }
    return {path, static_cast<std::size_t>(length)};
#else
    return {};
#endif
}

}
