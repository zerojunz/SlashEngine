#include "slash/scene3d/face_base.hpp"

#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/platform/file.hpp"
#include "slash/platform/process.hpp"
#include "slash/world/face.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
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

namespace slash::scene3d {
namespace {

namespace fs = std::filesystem;

std::mutex& source_mutex() {
    static std::mutex mutex;
    return mutex;
}

FaceBaseSource& source_slot() {
    static FaceBaseSource slot;
    return slot;
}

std::atomic<bool>& warned_missing() {
    static std::atomic<bool> warned{false};
    return warned;
}

std::atomic<std::uint64_t>& staging_counter() {
    static std::atomic<std::uint64_t> counter{0};
    return counter;
}

std::string unique_suffix() {
    const std::uint64_t n = staging_counter().fetch_add(1, std::memory_order_relaxed);
    const std::size_t tid = std::hash<std::thread::id>{}(std::this_thread::get_id());
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
#ifdef _WIN32
    const auto pid = static_cast<std::uint64_t>(_getpid());
#else
    const auto pid = static_cast<std::uint64_t>(getpid());
#endif
    return std::to_string(pid) + "-" + std::to_string(now) + "-" + std::to_string(tid) + "-" +
           std::to_string(n);
}

Result<fs::path> acquire_exclusive_dir(const fs::path& parent, std::string_view prefix) {
    for (int attempt = 0; attempt < 64; ++attempt) {
        const fs::path candidate = parent / (std::string(prefix) + "-" + unique_suffix());
        std::error_code ec;
        if (fs::create_directory(candidate, ec)) {
            return candidate;
        }
        if (ec && ec != std::errc::file_exists) {
            return make_error(ErrorCode::PlatformFailure, "could not create staging directory " +
                                                              candidate.string() + ": " +
                                                              ec.message());
        }
    }
    return make_error(ErrorCode::PlatformFailure,
                      "could not exclusively acquire staging directory under " + parent.string());
}

std::mutex& publish_mutex() {
    static std::mutex mutex;
    return mutex;
}

class PublishLock {
public:
    PublishLock() = default;
    PublishLock(const PublishLock&) = delete;
    PublishLock& operator=(const PublishLock&) = delete;
    PublishLock(PublishLock&&) = delete;
    PublishLock& operator=(PublishLock&&) = delete;

    ~PublishLock() { release(); }

    Result<void> acquire(const fs::path& lock_path) {
        in_proc_ = std::unique_lock<std::mutex>(publish_mutex());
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

constexpr std::array<std::string_view, 5> kExpectedHeadBones = {
    "Neck", "Head", "Jaw", "LeftEye", "RightEye",
};

constexpr std::array<int, 5> kExpectedHeadBoneParents = {
    -1, 0, 1, 1, 1,
};

constexpr std::array<std::string_view, 4> kExpectedExtraExpressions = {
    "cheekRaiserLeft",
    "cheekRaiserRight",
    "pupilDilateLeft",
    "pupilDilateRight",
};

Result<std::string> no_reader(std::string_view /*path*/) {
    return make_error(ErrorCode::NotFound, "no external file");
}

}

std::size_t FaceBase::vertex_count() const {
    if (rest.meshes.empty()) {
        return 0;
    }
    std::size_t total = 0;
    for (const ModelSurface& surface : rest.meshes[0].surfaces) {
        total += surface.vertices.size();
    }
    return total;
}

void set_face_base_source(FaceBaseSource source) {
    const std::scoped_lock lock(source_mutex());
    source_slot() = std::move(source);
    warned_missing().store(false, std::memory_order_relaxed);
}

Result<std::shared_ptr<const FaceBase>> face_base(bool force_stand_in) {
    if (force_stand_in || platform::environment_variable("SLASH_FACE_DATA") == "stand_in") {
        return stand_in_base();
    }
    FaceBaseSource source;
    {
        const std::scoped_lock lock(source_mutex());
        source = source_slot();
    }
    if (source) {
        return source();
    }
    if (!warned_missing().exchange(true, std::memory_order_relaxed)) {
        log::warn("face_data_missing",
                  {{"hint", "install face data with slash-cli data install face"}});
    }
    return stand_in_base();
}

Result<void> write_face_base(const FaceBase& base, std::string_view folder_path) {
    const fs::path folder(folder_path);
    if (base.rest.meshes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "face base has no head mesh");
    }

    Model packed = base.rest;
    ModelMesh& mesh = packed.meshes[0];
    const std::size_t total_modes = base.identity.size() + base.expressions.size();
    mesh.blend_shapes.clear();
    mesh.blend_shapes.reserve(total_modes);
    mesh.blend_weights.assign(total_modes, 0.0F);
    for (const FaceMode& m : base.identity) {
        mesh.blend_shapes.push_back(m.name);
    }
    for (const FaceMode& m : base.expressions) {
        mesh.blend_shapes.push_back(m.name);
    }

    std::vector<std::size_t> surface_starts(mesh.surfaces.size(), 0);
    std::size_t cursor = 0;
    for (std::size_t s = 0; s < mesh.surfaces.size(); ++s) {
        surface_starts[s] = cursor;
        cursor += mesh.surfaces[s].vertices.size();
        mesh.surfaces[s].blend_shapes.assign(total_modes, SurfaceBlendShape{});
        for (std::size_t m = 0; m < total_modes; ++m) {
            mesh.surfaces[s].blend_shapes[m].positions.assign(
                mesh.surfaces[s].vertices.size(), std::array<float, 3>{0.0F, 0.0F, 0.0F});
        }
    }

    const auto scatter_mode = [&](std::size_t mode_idx, const FaceMode& mode) {
        const std::size_t count = std::min(mode.vertices.size(), mode.offsets.size());
        for (std::size_t k = 0; k < count; ++k) {
            const std::uint32_t v = mode.vertices[k];
            for (std::size_t s = 0; s < mesh.surfaces.size(); ++s) {
                const std::size_t start = surface_starts[s];
                const std::size_t len = mesh.surfaces[s].vertices.size();
                if (v >= start && v < start + len) {
                    const Vec3& d = mode.offsets[k];
                    mesh.surfaces[s].blend_shapes[mode_idx].positions[v - start] = {
                        to_float(d.x), to_float(d.y), to_float(d.z)};
                    break;
                }
            }
        }
    };
    for (std::size_t i = 0; i < base.identity.size(); ++i) {
        scatter_mode(i, base.identity[i]);
    }
    for (std::size_t i = 0; i < base.expressions.size(); ++i) {
        scatter_mode(base.identity.size() + i, base.expressions[i]);
    }

    const auto glb = write_glb(packed, "base.glb", no_reader);
    if (!glb) {
        return glb.error();
    }

    json::Value meta = json::Object{};
    meta["code"] = static_cast<std::int64_t>(kStandardHeadVersion);
    meta["key"] = base.key;
    meta["stand_in"] = base.stand_in;

    json::Array modes_json;
    const auto push_mode = [&](const FaceMode& m, std::string_view kind) {
        json::Value item = json::Object{};
        item["name"] = m.name;
        item["kind"] = std::string(kind);
        item["sigma"] = static_cast<double>(m.sigma);
        modes_json.push_back(std::move(item));
    };
    for (const FaceMode& m : base.identity) {
        push_mode(m, "identity");
    }
    for (const FaceMode& m : base.expressions) {
        push_mode(m, "expression");
    }
    meta["modes"] = std::move(modes_json);

    json::Array lm_json;
    lm_json.reserve(base.landmarks.size());
    for (const std::uint32_t idx : base.landmarks) {
        lm_json.emplace_back(static_cast<std::int64_t>(idx));
    }
    meta["landmarks"] = std::move(lm_json);

    json::Array reg_json;
    reg_json.reserve(base.regions.size());
    for (const FaceRegion r : base.regions) {
        reg_json.emplace_back(static_cast<std::int64_t>(static_cast<std::uint8_t>(r)));
    }
    meta["regions"] = std::move(reg_json);

    const std::string meta_text = json::write(meta, json::Style::Compact);
    json::Array slider_arr;
    slider_arr.reserve(base.region_sliders.size());
    for (const RegionSlider& slider : base.region_sliders) {
        json::Value entry = json::Object{};
        entry["name"] = slider.name;
        entry["family"] = slider.family;
        const char* kind_str = "distance";
        if (slider.measure.kind == FaceMeasure::Kind::Angle) {
            kind_str = "angle";
        } else if (slider.measure.kind == FaceMeasure::Kind::Projection) {
            kind_str = "projection";
        }
        entry["kind"] = kind_str;
        entry["landmarks"] = json::Array{static_cast<std::int64_t>(slider.measure.landmarks[0]),
                                         static_cast<std::int64_t>(slider.measure.landmarks[1]),
                                         static_cast<std::int64_t>(slider.measure.landmarks[2])};
        entry["axis"] = json::Array{static_cast<double>(to_float(slider.measure.axis.x)),
                                    static_cast<double>(to_float(slider.measure.axis.y)),
                                    static_cast<double>(to_float(slider.measure.axis.z))};
        entry["sigma"] = slider.sigma;
        entry["safe_limit"] = slider.safe_limit;
        json::Array dir_arr;
        dir_arr.reserve(slider.direction.size());
        for (const double d : slider.direction) {
            dir_arr.emplace_back(d);
        }
        entry["direction"] = std::move(dir_arr);
        json::Array verts_arr;
        verts_arr.reserve(slider.vertices.size());
        for (const std::uint32_t v : slider.vertices) {
            verts_arr.emplace_back(static_cast<std::int64_t>(v));
        }
        entry["vertices"] = std::move(verts_arr);
        json::Array fall_arr;
        fall_arr.reserve(slider.falloff.size());
        for (const float f : slider.falloff) {
            fall_arr.emplace_back(static_cast<double>(f));
        }
        entry["falloff"] = std::move(fall_arr);
        slider_arr.push_back(std::move(entry));
    }
    const std::string regions_text =
        json::write(json::Value(std::move(slider_arr)), json::Style::Compact);

    std::error_code ec;
    const fs::path parent = folder.parent_path();
    if (!parent.empty()) {
        fs::create_directories(parent, ec);
        if (ec) {
            return make_error(ErrorCode::PlatformFailure, "could not create directory " +
                                                              parent.string() + ": " +
                                                              ec.message());
        }
    }

    const fs::path stage_parent = parent.empty() ? fs::path(".") : parent;
    const auto acquired =
        acquire_exclusive_dir(stage_parent, ".partial-" + folder.filename().string());
    if (!acquired) {
        return acquired.error();
    }
    const fs::path& staging = acquired.value();
    const std::string tag = unique_suffix();

    const auto fail_cleanup = [&](Error err) -> Result<void> {
        std::error_code rm_ec;
        fs::remove_all(staging, rm_ec);
        return err;
    };

    if (const auto w = platform::write_file((staging / "base.glb").string(), glb.value()); !w) {
        return fail_cleanup(w.error());
    }
    if (const auto w = platform::write_file((staging / "base.shapes.json").string(), meta_text);
        !w) {
        return fail_cleanup(w.error());
    }
    if (const auto w = platform::write_file((staging / "regions.json").string(), regions_text);
        !w) {
        return fail_cleanup(w.error());
    }

    PublishLock pub_lock;
    if (const auto lk = pub_lock.acquire(stage_parent / (".lock-" + folder.filename().string()));
        !lk) {
        return fail_cleanup(lk.error());
    }

    if (const auto winner = read_face_base(folder.string());
        winner && winner.value()->key == base.key) {
        std::error_code rm_ec;
        fs::remove_all(staging, rm_ec);
        return {};
    }

    fs::rename(staging, folder, ec);
    if (!ec) {
        return {};
    }

    std::error_code exists_ec;
    if (!fs::exists(folder, exists_ec)) {
        return fail_cleanup(
            make_error(ErrorCode::PlatformFailure, "could not publish face base into " +
                                                       folder.string() + ": " + ec.message()));
    }

    const fs::path backup = stage_parent / (".backup-" + folder.filename().string() + "-" + tag);
    std::error_code mv_ec;
    fs::rename(folder, backup, mv_ec);
    if (mv_ec) {
        return fail_cleanup(
            make_error(ErrorCode::PlatformFailure, "could not replace face base at " +
                                                       folder.string() + ": " + mv_ec.message()));
    }

    std::error_code pub_ec;
    fs::rename(staging, folder, pub_ec);
    if (pub_ec) {
        std::error_code restore_ec;
        fs::rename(backup, folder, restore_ec);
        std::string msg =
            "could not publish face base into " + folder.string() + ": " + pub_ec.message();
        if (restore_ec) {
            msg += "; also failed to restore previous cache from " + backup.string() + ": " +
                   restore_ec.message();
        }
        return fail_cleanup(make_error(ErrorCode::PlatformFailure, msg));
    }
    std::error_code rm_ec;
    fs::remove_all(backup, rm_ec);
    return {};
}

Result<std::shared_ptr<const FaceBase>> read_face_base(std::string_view folder_path) {
    const fs::path folder(folder_path);
    const fs::path glb_path = folder / "base.glb";
    const fs::path shapes_path = folder / "base.shapes.json";
    const fs::path regions_path = folder / "regions.json";
    std::error_code ec;
    if (!fs::is_regular_file(glb_path, ec) || !fs::is_regular_file(shapes_path, ec) ||
        !fs::is_regular_file(regions_path, ec)) {
        return make_error(ErrorCode::NotFound, "incomplete face base cache in " + folder.string());
    }

    const auto regions_bytes = platform::read_file(regions_path.string());
    if (!regions_bytes) {
        return regions_bytes.error();
    }
    const auto parsed_regions = json::parse(regions_bytes.value());
    if (!parsed_regions || !parsed_regions.value().is_array()) {
        return make_error(ErrorCode::InvalidArgument, "invalid regions.json in face base cache");
    }

    const auto shapes_bytes = platform::read_file(shapes_path.string());
    if (!shapes_bytes) {
        return shapes_bytes.error();
    }
    const auto parsed = json::parse(shapes_bytes.value());
    if (!parsed || !parsed.value().is_object()) {
        return make_error(ErrorCode::InvalidArgument, "invalid base.shapes.json");
    }
    const json::Value& doc = parsed.value();
    const json::Value* code = doc.find("code");
    if (code == nullptr || !code->is_int() || code->as_int() != kStandardHeadVersion) {
        return make_error(ErrorCode::InvalidArgument, "stale face base cache version");
    }
    const json::Value* key = doc.find("key");
    if (key == nullptr || !key->is_string() || key->as_string().empty()) {
        return make_error(ErrorCode::InvalidArgument, "base.shapes.json missing key");
    }
    const json::Value* stand_in = doc.find("stand_in");
    if (stand_in == nullptr || !stand_in->is_bool()) {
        return make_error(ErrorCode::InvalidArgument, "base.shapes.json missing stand_in");
    }
    const json::Value* modes = doc.find("modes");
    const json::Value* lm = doc.find("landmarks");
    const json::Value* reg = doc.find("regions");
    if (modes == nullptr || !modes->is_array() || lm == nullptr || !lm->is_array() ||
        reg == nullptr || !reg->is_array()) {
        return make_error(ErrorCode::InvalidArgument,
                          "base.shapes.json missing modes, landmarks, or regions");
    }

    const auto glb_bytes = platform::read_file(glb_path.string());
    if (!glb_bytes) {
        return glb_bytes.error();
    }
    auto loaded = load_model(glb_bytes.value(), glb_path.string(), no_reader);
    if (!loaded) {
        return loaded.error();
    }
    if (loaded.value().meshes.empty() || loaded.value().meshes[0].surfaces.size() != 11) {
        return make_error(ErrorCode::InvalidArgument, "base.glb has invalid head surface layout");
    }
    if (loaded.value().parts.empty() || loaded.value().parts[0].mesh != 0) {
        return make_error(ErrorCode::InvalidArgument, "base.glb has no drawable head part");
    }
    if (!loaded.value().nodes.empty() &&
        (loaded.value().parts[0].node_index < 0 ||
         static_cast<std::size_t>(loaded.value().parts[0].node_index) >=
             loaded.value().nodes.size())) {
        return make_error(ErrorCode::InvalidArgument, "base.glb head part has invalid node_index");
    }
    if (!stand_in->as_bool()) {
        if (loaded.value().parts[0].skin != 0 || loaded.value().skins.size() != 1 ||
            loaded.value().skins[0].joints.size() != kExpectedHeadBones.size() ||
            loaded.value().skins[0].inverse_binds.size() != kExpectedHeadBones.size()) {
            return make_error(ErrorCode::InvalidArgument, "base.glb has invalid head skin layout");
        }
        for (std::size_t b = 0; b < kExpectedHeadBones.size(); ++b) {
            const std::size_t ni = loaded.value().skins[0].joints[b];
            if (ni >= loaded.value().nodes.size() ||
                loaded.value().nodes[ni].name != kExpectedHeadBones[b]) {
                return make_error(ErrorCode::InvalidArgument,
                                  "base.glb head skin joint hierarchy is invalid");
            }
            for (std::size_t prev = 0; prev < b; ++prev) {
                if (loaded.value().skins[0].joints[prev] == ni) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "base.glb head skin has duplicate joint indices");
                }
            }
            const int expected_parent =
                kExpectedHeadBoneParents[b] < 0
                    ? -1
                    : static_cast<int>(loaded.value().skins[0].joints[static_cast<std::size_t>(
                          kExpectedHeadBoneParents[b])]);
            if (loaded.value().nodes[ni].parent != expected_parent) {
                return make_error(ErrorCode::InvalidArgument,
                                  "base.glb head skin joint parent hierarchy is invalid");
            }
        }
    }

    auto out = std::make_shared<FaceBase>();
    out->key = key->as_string();
    out->stand_in = stand_in->as_bool();
    out->rest = std::move(loaded).value();
    ModelMesh& mesh = out->rest.meshes[0];
    const std::size_t vcount = out->vertex_count();

    const auto& mode_arr = modes->as_array();
    if (mesh.blend_shapes.size() != mode_arr.size()) {
        return make_error(ErrorCode::InvalidArgument,
                          "base.glb mode count disagrees with metadata");
    }
    bool saw_expression = false;
    for (std::size_t m = 0; m < mode_arr.size(); ++m) {
        const json::Value& item = mode_arr[m];
        if (!item.is_object()) {
            return make_error(ErrorCode::InvalidArgument, "base.shapes.json mode is not an object");
        }
        const json::Value* name_val = item.find("name");
        const json::Value* sigma_val = item.find("sigma");
        const json::Value* kind_val = item.find("kind");
        if (name_val == nullptr || !name_val->is_string() || sigma_val == nullptr ||
            !sigma_val->is_number() || kind_val == nullptr || !kind_val->is_string()) {
            return make_error(ErrorCode::InvalidArgument, "base.shapes.json mode missing fields");
        }
        const auto sigma_f = static_cast<float>(sigma_val->as_double());
        if (!std::isfinite(sigma_val->as_double()) || !std::isfinite(sigma_f) || sigma_f <= 0.0F) {
            return make_error(ErrorCode::InvalidArgument,
                              "base.shapes.json mode has invalid float sigma");
        }
        if (mesh.blend_shapes[m] != name_val->as_string()) {
            return make_error(ErrorCode::InvalidArgument,
                              "base.glb mode name disagrees with metadata");
        }
        const std::string& kind = kind_val->as_string();
        if (kind != "identity" && kind != "expression") {
            return make_error(ErrorCode::InvalidArgument,
                              "base.shapes.json has unknown mode kind: " + kind);
        }
        if (kind == "expression") {
            saw_expression = true;
        } else if (saw_expression) {
            return make_error(ErrorCode::InvalidArgument,
                              "base.shapes.json identity mode appears after expression mode");
        }

        FaceMode mode;
        mode.name = name_val->as_string();
        mode.sigma = sigma_f;

        std::size_t offset = 0;
        for (const ModelSurface& surface : mesh.surfaces) {
            if (m < surface.blend_shapes.size()) {
                const auto& pos = surface.blend_shapes[m].positions;
                for (std::size_t i = 0; i < pos.size(); ++i) {
                    if (pos[i][0] != 0.0F || pos[i][1] != 0.0F || pos[i][2] != 0.0F) {
                        mode.vertices.push_back(static_cast<std::uint32_t>(offset + i));
                        mode.offsets.push_back(Vec3{static_cast<real_t>(pos[i][0]),
                                                    static_cast<real_t>(pos[i][1]),
                                                    static_cast<real_t>(pos[i][2])});
                    }
                }
            }
            offset += surface.vertices.size();
        }
        if (kind == "identity") {
            out->identity.push_back(std::move(mode));
        } else {
            out->expressions.push_back(std::move(mode));
        }
    }

    const auto& arkit_names = world::face_expression_names();
    if (out->expressions.size() != arkit_names.size() + kExpectedExtraExpressions.size()) {
        return make_error(ErrorCode::InvalidArgument,
                          "base.shapes.json has wrong expression count");
    }
    for (std::size_t i = 0; i < arkit_names.size(); ++i) {
        if (out->expressions[i].name != arkit_names[i]) {
            return make_error(ErrorCode::InvalidArgument,
                              "base.shapes.json expression name mismatch");
        }
    }
    for (std::size_t i = 0; i < kExpectedExtraExpressions.size(); ++i) {
        if (out->expressions[arkit_names.size() + i].name != kExpectedExtraExpressions[i]) {
            return make_error(ErrorCode::InvalidArgument,
                              "base.shapes.json extra expression name mismatch");
        }
    }

    mesh.blend_shapes.clear();
    mesh.blend_weights.clear();
    for (ModelSurface& surface : mesh.surfaces) {
        surface.blend_shapes.clear();
    }

    const auto& lm_arr = lm->as_array();
    if (lm_arr.size() != world::standard_landmark_names().size()) {
        return make_error(ErrorCode::InvalidArgument, "base.shapes.json wrong landmark count");
    }
    out->landmarks.reserve(lm_arr.size());
    for (const json::Value& idx : lm_arr) {
        if (!idx.is_int() || idx.as_int() < 0 || static_cast<std::size_t>(idx.as_int()) >= vcount) {
            return make_error(ErrorCode::InvalidArgument,
                              "base.shapes.json invalid landmark index");
        }
        out->landmarks.push_back(static_cast<std::uint32_t>(idx.as_int()));
    }

    const auto& reg_arr = reg->as_array();
    if (reg_arr.size() != vcount) {
        return make_error(ErrorCode::InvalidArgument, "base.shapes.json wrong region count");
    }
    out->regions.reserve(reg_arr.size());
    for (const json::Value& r : reg_arr) {
        if (!r.is_int() || r.as_int() < 0 ||
            r.as_int() > static_cast<std::int64_t>(FaceRegion::Interior)) {
            return make_error(ErrorCode::InvalidArgument, "base.shapes.json invalid region value");
        }
        out->regions.push_back(static_cast<FaceRegion>(static_cast<std::uint8_t>(r.as_int())));
    }

    const auto& slider_defs = world::face_sliders();
    const auto& rs_arr = parsed_regions.value().as_array();
    if (rs_arr.size() != slider_defs.size()) {
        return make_error(ErrorCode::InvalidArgument, "regions.json wrong slider count");
    }
    out->region_sliders.reserve(rs_arr.size());
    for (std::size_t i = 0; i < rs_arr.size(); ++i) {
        const json::Value& item = rs_arr[i];
        if (!item.is_object()) {
            return make_error(ErrorCode::InvalidArgument,
                              "regions.json slider entry is not an object");
        }
        const json::Value* sname = item.find("name");
        const json::Value* sfam = item.find("family");
        const json::Value* skind = item.find("kind");
        const json::Value* slms = item.find("landmarks");
        const json::Value* saxis = item.find("axis");
        const json::Value* ssigma = item.find("sigma");
        const json::Value* ssafe = item.find("safe_limit");
        const json::Value* sdir = item.find("direction");
        const json::Value* sverts = item.find("vertices");
        const json::Value* sfall = item.find("falloff");
        if (sname == nullptr || !sname->is_string() || sname->as_string() != slider_defs[i].name ||
            sfam == nullptr || !sfam->is_string() || sfam->as_string() != slider_defs[i].family ||
            skind == nullptr || !skind->is_string() || slms == nullptr || !slms->is_array() ||
            slms->as_array().size() != 3 || saxis == nullptr || !saxis->is_array() ||
            saxis->as_array().size() != 3 || ssigma == nullptr || !ssigma->is_number() ||
            !std::isfinite(ssigma->as_double()) || ssigma->as_double() < 0.0 || ssafe == nullptr ||
            !ssafe->is_number() || !std::isfinite(ssafe->as_double()) || ssafe->as_double() < 0.0 ||
            sdir == nullptr || !sdir->is_array() || sverts == nullptr || !sverts->is_array() ||
            sfall == nullptr || !sfall->is_array() ||
            sverts->as_array().size() != sfall->as_array().size()) {
            return make_error(ErrorCode::InvalidArgument, "regions.json invalid slider entry");
        }
        RegionSlider rs;
        rs.name = sname->as_string();
        rs.family = sfam->as_string();
        if (skind->as_string() == "distance") {
            rs.measure.kind = FaceMeasure::Kind::Distance;
        } else if (skind->as_string() == "angle") {
            rs.measure.kind = FaceMeasure::Kind::Angle;
        } else if (skind->as_string() == "projection") {
            rs.measure.kind = FaceMeasure::Kind::Projection;
        } else {
            return make_error(ErrorCode::InvalidArgument, "regions.json invalid measure kind");
        }
        for (std::size_t k = 0; k < 3; ++k) {
            const json::Value& lv = slms->as_array()[k];
            if (!lv.is_int() || lv.as_int() < 0 ||
                static_cast<std::size_t>(lv.as_int()) >= out->landmarks.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "regions.json invalid landmark index");
            }
            rs.measure.landmarks[k] = static_cast<std::uint32_t>(lv.as_int());
        }
        for (std::size_t k = 0; k < 3; ++k) {
            const json::Value& av = saxis->as_array()[k];
            if (!av.is_number() || !std::isfinite(av.as_double()) ||
                !std::isfinite(static_cast<float>(av.as_double()))) {
                return make_error(ErrorCode::InvalidArgument, "regions.json invalid measure axis");
            }
        }
        rs.measure.axis = {static_cast<real_t>(saxis->as_array()[0].as_double()),
                           static_cast<real_t>(saxis->as_array()[1].as_double()),
                           static_cast<real_t>(saxis->as_array()[2].as_double())};
        rs.sigma = ssigma->as_double();
        rs.safe_limit = ssafe->as_double();
        if ((rs.sigma > 0.0) != (rs.safe_limit > 0.0) || rs.safe_limit > (3.0 * rs.sigma) + 1e-9) {
            return make_error(ErrorCode::InvalidArgument,
                              "regions.json inconsistent sigma and safe_limit");
        }
        const auto& d_arr = sdir->as_array();
        if (rs.sigma > 0.0 && d_arr.size() != out->identity.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "regions.json slider direction length mismatch");
        }
        if (rs.sigma == 0.0 && !d_arr.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "regions.json unavailable slider has non-empty direction");
        }
        rs.direction.reserve(d_arr.size());
        for (const json::Value& dv : d_arr) {
            if (!dv.is_number() || !std::isfinite(dv.as_double())) {
                return make_error(ErrorCode::InvalidArgument,
                                  "regions.json invalid direction value");
            }
            rs.direction.push_back(dv.as_double());
        }
        const auto& v_arr = sverts->as_array();
        const auto& f_arr = sfall->as_array();
        rs.vertices.reserve(v_arr.size());
        rs.falloff.reserve(f_arr.size());
        for (std::size_t k = 0; k < v_arr.size(); ++k) {
            if (!v_arr[k].is_int() || v_arr[k].as_int() < 0 ||
                static_cast<std::size_t>(v_arr[k].as_int()) >= vcount || !f_arr[k].is_number() ||
                !std::isfinite(f_arr[k].as_double()) || f_arr[k].as_double() < 0.0 ||
                f_arr[k].as_double() > 1.0) {
                return make_error(ErrorCode::InvalidArgument,
                                  "regions.json invalid vertex falloff");
            }
            rs.vertices.push_back(static_cast<std::uint32_t>(v_arr[k].as_int()));
            rs.falloff.push_back(static_cast<float>(f_arr[k].as_double()));
        }
        out->region_sliders.push_back(std::move(rs));
    }
    return std::shared_ptr<const FaceBase>(std::move(out));
}

}
