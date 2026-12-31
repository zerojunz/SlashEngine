#pragma once

#include "slash/core/jobs.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/face_base.hpp"
#include "slash/scene3d/model.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace slash::scene3d {

enum class IctPartKind : std::uint8_t {
    Face = 0,
    BackHead = 1,
    GumsTongue = 2,
    Teeth = 3,
    EyeLeft = 4,
    EyeRight = 5,
    TearFilm = 6,
    EyeOcclusion = 7,
    Eyelashes = 8,
};

struct IctParts {
    std::pair<std::uint32_t, std::uint32_t> face{0, 0};
    std::pair<std::uint32_t, std::uint32_t> gums_tongue{0, 0};
    std::pair<std::uint32_t, std::uint32_t> teeth{0, 0};
    std::pair<std::uint32_t, std::uint32_t> eyelashes{0, 0};
};

struct IctData {
    std::vector<Vec3> neutral;
    std::vector<std::array<std::uint32_t, 3>> triangles;
    std::vector<Vec2> uvs;
    std::vector<std::array<std::uint32_t, 3>> uv_triangles;
    std::vector<IctPartKind> triangle_parts;
    std::vector<std::vector<Vec3>> identity;
    std::vector<std::pair<std::string, std::vector<Vec3>>> expressions;
    IctParts parts;
    std::array<std::uint32_t, 68> multipie{};
    bool has_part_materials = false;
    bool has_multipie = false;
};

struct MhrData {
    Model head;
    std::vector<std::string> identity_names;
    std::array<Vec3, 5> bone_world_positions{};
    std::array<bool, 5> has_bone_world_positions{};
    bool extracted_from_body = false;
};

struct Joined {
    std::vector<Vec3> positions;
    std::vector<std::array<std::uint32_t, 3>> triangles;
    std::vector<Vec2> uvs;
    std::vector<std::array<std::uint32_t, 3>> uv_triangles;
    std::vector<std::uint32_t> from_ict;
    std::vector<std::uint32_t> from_mhr;
    std::vector<std::uint32_t> band;
    std::vector<float> band_t;
    std::array<double, 4> ict_rotation{1.0, 0.0, 0.0, 0.0};
    std::array<double, 3> ict_translation{0.0, 0.0, 0.0};
    double ict_scale = 1.0;
};

[[nodiscard]] Result<IctData> read_ict(const std::filesystem::path& folder,
                                       const ModelReader& read);

[[nodiscard]] Result<MhrData> read_mhr(const std::filesystem::path& folder,
                                       const ModelReader& read);

[[nodiscard]] Result<Joined> join_heads(const IctData& ict, const MhrData& mhr);

[[nodiscard]] Result<FaceBase> build_face_base(const IctData& ict, const MhrData& mhr,
                                               jobs::Pool* pool = nullptr);

[[nodiscard]] inline Result<void> write_face_base(const FaceBase& base,
                                                  const std::filesystem::path& folder) {
    return write_face_base(base, std::string_view(folder.string()));
}

[[nodiscard]] inline Result<std::shared_ptr<const FaceBase>>
read_face_base(const std::filesystem::path& folder) {
    return read_face_base(std::string_view(folder.string()));
}

}
