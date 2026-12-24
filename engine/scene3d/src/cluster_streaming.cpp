#include "slash/scene3d/cluster_streaming.hpp"

#include "slash/core/bits.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <meshoptimizer.h>
#include <string>
#include <unordered_map>
#include <utility>

namespace slash::scene3d {

namespace {

constexpr std::array<std::uint8_t, 4> kMagic{'S', 'L', 'C', 'P'};
constexpr std::uint32_t kLegacyVersion = 1;
constexpr std::uint32_t kVersion = 2;
constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kIndexFixedBytes = 16;
constexpr std::size_t kClusterIndexBytesV1 = 64;
constexpr std::size_t kClusterIndexBytesV2 = 76;
constexpr std::size_t kGroupIndexBytesV1 = 40;
constexpr std::size_t kGroupIndexBytesV2 = 44;
constexpr int kVertexEncodeLevel = 2;
constexpr int kVertexEncodeVersion = 1;
constexpr float kNotWanted = -std::numeric_limits<float>::infinity();

class Writer {
public:
    void u32(std::uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8) {
            bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFU));
        }
    }
    void u64(std::uint64_t value) {
        u32(static_cast<std::uint32_t>(value & 0xFFFFFFFFU));
        u32(static_cast<std::uint32_t>(value >> 32U));
    }
    void i32(int value) { u32(static_cast<std::uint32_t>(value)); }
    void f32(float value) { u32(bit_cast<std::uint32_t>(value)); }
    void vec(const Vec3f& value) {
        f32(value.x);
        f32(value.y);
        f32(value.z);
    }
    void bounds(const ClusterBounds& value) {
        vec(value.center);
        f32(value.radius);
        f32(value.error);
    }
    void raw(std::span<const std::uint8_t> data) {
        bytes.insert(bytes.end(), data.begin(), data.end());
    }

    std::vector<std::uint8_t> bytes;
};

class Reader {
public:
    explicit Reader(const std::vector<std::uint8_t>& from) : bytes_(from) {}

    std::uint32_t u32() {
        if (at_ + 4 > bytes_.size()) {
            short_ = true;
            return 0;
        }
        std::uint32_t value = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            value |= static_cast<std::uint32_t>(bytes_[at_ + k]) << (8U * k);
        }
        at_ += 4;
        return value;
    }
    std::uint64_t u64() {
        const std::uint64_t low = u32();
        return low | (static_cast<std::uint64_t>(u32()) << 32U);
    }
    int i32() { return static_cast<int>(u32()); }
    float f32() { return bit_cast<float>(u32()); }
    Vec3f vec() {
        const float x = f32();
        const float y = f32();
        const float z = f32();
        return {x, y, z};
    }
    ClusterBounds bounds() {
        const Vec3f center = vec();
        const float radius = f32();
        const float error = f32();
        return {.center = center, .radius = radius, .error = error};
    }
    [[nodiscard]] bool short_read() const noexcept { return short_; }
    [[nodiscard]] bool done() const noexcept { return at_ == bytes_.size(); }

private:
    const std::vector<std::uint8_t>& bytes_;
    std::size_t at_ = 0;
    bool short_ = false;
};

Error bad_file(const std::string& why) {
    return Error{.code = ErrorCode::InvalidArgument, .message = "cluster page file: " + why};
}

}

std::vector<std::uint8_t> write_cluster_pages(const ClusterHierarchy& hierarchy) {
    constexpr std::uint64_t kMaxU32 = std::numeric_limits<std::uint32_t>::max();
    constexpr std::uint64_t kMaxU64 = std::numeric_limits<std::uint64_t>::max();
    if (hierarchy.clusters.size() > kMaxU32 || hierarchy.groups.size() > kMaxU32) {
        return {};
    }
    Writer index;
    index.u32(static_cast<std::uint32_t>(hierarchy.clusters.size()));
    index.u64(hierarchy.source_triangles);
    index.i32(hierarchy.levels);
    for (const Cluster& cluster : hierarchy.clusters) {
        if (cluster.indices.size() > kMaxU32) {
            return {};
        }
        index.bounds(cluster.bounds);
        index.vec(cluster.cone.apex);
        index.vec(cluster.cone.axis);
        index.f32(cluster.cone.cutoff);
        index.i32(cluster.refined);
        index.i32(cluster.group);
        index.i32(cluster.depth);
        index.u32(static_cast<std::uint32_t>(cluster.indices.size()));
    }
    std::uint64_t index_bytes = index.bytes.size();
    if (index_bytes > kMaxU32) {
        return {};
    }
    for (const ClusterGroup& group : hierarchy.groups) {
        if (static_cast<std::uint64_t>(group.clusters.size()) >
            (kMaxU32 - kGroupIndexBytesV1) / 4ULL) {
            return {};
        }
        const std::uint64_t add =
            static_cast<std::uint64_t>(kGroupIndexBytesV1) + (group.clusters.size() * 4ULL);
        if (add > kMaxU32 || index_bytes > kMaxU32 - add) {
            return {};
        }
        index_bytes += add;
    }
    if (index_bytes > kMaxU64 - kHeaderBytes) {
        return {};
    }
    std::uint64_t offset = kHeaderBytes + index_bytes;
    Writer pages;
    for (const ClusterGroup& group : hierarchy.groups) {
        if (group.clusters.size() > kMaxU32) {
            return {};
        }
        index.bounds(group.simplified);
        index.i32(group.depth);
        index.u32(static_cast<std::uint32_t>(group.clusters.size()));
        std::uint64_t bytes = 0;
        for (const std::uint32_t c : group.clusters) {
            if (c >= hierarchy.clusters.size()) {
                return {};
            }
            index.u32(c);
            const std::uint64_t c_bytes =
                static_cast<std::uint64_t>(hierarchy.clusters[c].indices.size()) * 4ULL;
            if (c_bytes > kMaxU32 || bytes > kMaxU32 - c_bytes) {
                return {};
            }
            bytes += c_bytes;
            for (const std::uint32_t i : hierarchy.clusters[c].indices) {
                pages.u32(i);
            }
        }
        if (offset > kMaxU64 - bytes) {
            return {};
        }
        index.u64(offset);
        index.u32(static_cast<std::uint32_t>(bytes));
        offset += bytes;
    }
    if (index.bytes.size() > kMaxU32) {
        return {};
    }
    Writer out;
    out.bytes.assign(kMagic.begin(), kMagic.end());
    out.u32(kLegacyVersion);
    out.u32(static_cast<std::uint32_t>(index.bytes.size()));
    out.u32(static_cast<std::uint32_t>(hierarchy.groups.size()));
    out.bytes.insert(out.bytes.end(), index.bytes.begin(), index.bytes.end());
    out.bytes.insert(out.bytes.end(), pages.bytes.begin(), pages.bytes.end());
    return std::move(out.bytes);
}

std::vector<std::uint8_t> write_cluster_pages(const ClusterHierarchy& hierarchy,
                                              std::span<const render::Vertex3D> vertices) {
    constexpr std::uint64_t kMaxU32 = std::numeric_limits<std::uint32_t>::max();
    constexpr std::uint64_t kMaxU64 = std::numeric_limits<std::uint64_t>::max();
    if (hierarchy.clusters.size() > kMaxU32 || hierarchy.groups.size() > kMaxU32) {
        return {};
    }

    const std::size_t cluster_count = hierarchy.clusters.size();
    std::vector<std::uint32_t> vertex_counts(cluster_count, 0);
    std::vector<std::uint32_t> index_counts(cluster_count, 0);
    std::vector<std::vector<std::uint8_t>> encoded_vertices(cluster_count);
    std::vector<std::vector<std::uint8_t>> encoded_indices(cluster_count);

    std::unordered_map<std::uint32_t, std::uint32_t> remap;
    std::vector<render::Vertex3D> local_vertices;
    std::vector<std::uint32_t> local_indices;

    for (std::size_t c = 0; c < cluster_count; ++c) {
        const Cluster& cluster = hierarchy.clusters[c];
        if (cluster.indices.size() % 3 != 0 || cluster.indices.size() > kMaxU32) {
            return {};
        }
        if (cluster.indices.empty()) {
            continue;
        }
        remap.clear();
        remap.reserve(cluster.indices.size());
        local_vertices.clear();
        local_indices.clear();
        local_indices.reserve(cluster.indices.size());
        for (const std::uint32_t global_index : cluster.indices) {
            if (global_index >= vertices.size()) {
                return {};
            }
            const auto [it, inserted] =
                remap.try_emplace(global_index, static_cast<std::uint32_t>(local_vertices.size()));
            if (inserted) {
                local_vertices.push_back(vertices[global_index]);
            }
            local_indices.push_back(it->second);
        }
        const std::size_t vcount = local_vertices.size();
        const std::size_t icount = local_indices.size();
        if (vcount > kMaxU32 || icount > kMaxU32) {
            return {};
        }

        const std::size_t vbound =
            meshopt_encodeVertexBufferBound(vcount, sizeof(render::Vertex3D));
        encoded_vertices[c].resize(vbound);
        const std::size_t vsize = meshopt_encodeVertexBufferLevel(
            encoded_vertices[c].data(), vbound, local_vertices.data(), vcount,
            sizeof(render::Vertex3D), kVertexEncodeLevel, kVertexEncodeVersion);
        if (vsize == 0 || vsize > kMaxU32) {
            return {};
        }
        encoded_vertices[c].resize(vsize);

        const std::size_t ibound = meshopt_encodeIndexBufferBound(icount, vcount);
        encoded_indices[c].resize(ibound);
        const std::size_t isize = meshopt_encodeIndexBuffer(encoded_indices[c].data(), ibound,
                                                            local_indices.data(), icount);
        if (isize == 0 || isize > kMaxU32) {
            return {};
        }
        encoded_indices[c].resize(isize);

        vertex_counts[c] = static_cast<std::uint32_t>(vcount);
        index_counts[c] = static_cast<std::uint32_t>(icount);
    }

    Writer index;
    index.u32(static_cast<std::uint32_t>(cluster_count));
    index.u64(hierarchy.source_triangles);
    index.i32(hierarchy.levels);
    for (std::size_t c = 0; c < cluster_count; ++c) {
        const Cluster& cluster = hierarchy.clusters[c];
        index.bounds(cluster.bounds);
        index.vec(cluster.cone.apex);
        index.vec(cluster.cone.axis);
        index.f32(cluster.cone.cutoff);
        index.i32(cluster.refined);
        index.i32(cluster.group);
        index.i32(cluster.depth);
        index.u32(index_counts[c]);
        index.u32(vertex_counts[c]);
        index.u32(static_cast<std::uint32_t>(encoded_vertices[c].size()));
        index.u32(static_cast<std::uint32_t>(encoded_indices[c].size()));
    }

    std::uint64_t index_bytes = index.bytes.size();
    if (index_bytes > kMaxU32) {
        return {};
    }
    for (const ClusterGroup& group : hierarchy.groups) {
        if (static_cast<std::uint64_t>(group.clusters.size()) >
            (kMaxU32 - kGroupIndexBytesV2) / 4ULL) {
            return {};
        }
        const std::uint64_t add =
            static_cast<std::uint64_t>(kGroupIndexBytesV2) + (group.clusters.size() * 4ULL);
        if (add > kMaxU32 || index_bytes > kMaxU32 - add) {
            return {};
        }
        index_bytes += add;
    }
    if (index_bytes > kMaxU64 - kHeaderBytes) {
        return {};
    }
    std::uint64_t offset = kHeaderBytes + index_bytes;

    Writer pages;
    for (const ClusterGroup& group : hierarchy.groups) {
        index.bounds(group.simplified);
        index.i32(group.depth);
        index.u32(static_cast<std::uint32_t>(group.clusters.size()));
        std::uint64_t encoded_bytes = 0;
        std::uint64_t decoded_bytes = 0;
        for (const std::uint32_t c : group.clusters) {
            if (c >= cluster_count) {
                return {};
            }
            index.u32(c);
            const std::uint64_t c_encoded = static_cast<std::uint64_t>(encoded_vertices[c].size()) +
                                            static_cast<std::uint64_t>(encoded_indices[c].size());
            const std::uint64_t c_decoded =
                (static_cast<std::uint64_t>(vertex_counts[c]) * sizeof(render::Vertex3D)) +
                (static_cast<std::uint64_t>(index_counts[c]) * sizeof(std::uint32_t));
            if (c_encoded > kMaxU32 || encoded_bytes > kMaxU32 - c_encoded || c_decoded > kMaxU32 ||
                decoded_bytes > kMaxU32 - c_decoded) {
                return {};
            }
            encoded_bytes += c_encoded;
            decoded_bytes += c_decoded;
            pages.raw(encoded_vertices[c]);
            pages.raw(encoded_indices[c]);
        }
        if (offset > kMaxU64 - encoded_bytes) {
            return {};
        }
        index.u64(offset);
        index.u32(static_cast<std::uint32_t>(encoded_bytes));
        index.u32(static_cast<std::uint32_t>(decoded_bytes));
        offset += encoded_bytes;
    }

    if (index.bytes.size() > kMaxU32) {
        return {};
    }
    Writer out;
    out.bytes.reserve(kHeaderBytes + index.bytes.size() + pages.bytes.size());
    out.bytes.assign(kMagic.begin(), kMagic.end());
    out.u32(kVersion);
    out.u32(static_cast<std::uint32_t>(index.bytes.size()));
    out.u32(static_cast<std::uint32_t>(hierarchy.groups.size()));
    out.bytes.insert(out.bytes.end(), index.bytes.begin(), index.bytes.end());
    out.bytes.insert(out.bytes.end(), pages.bytes.begin(), pages.bytes.end());
    return std::move(out.bytes);
}

ClusterPageReader cluster_pages_in_memory(std::shared_ptr<const std::vector<std::uint8_t>> file) {
    return [file = std::move(file)](std::uint64_t offset,
                                    std::size_t bytes) -> Result<std::vector<std::uint8_t>> {
        if (offset > file->size() || bytes > file->size() - offset) {
            return bad_file("a read past its end");
        }
        const auto from = file->begin() + static_cast<std::ptrdiff_t>(offset);
        return std::vector<std::uint8_t>(from, from + static_cast<std::ptrdiff_t>(bytes));
    };
}

Result<ClusterPageIndex> read_cluster_page_index(const ClusterPageReader& read) {
    constexpr std::uint64_t kMaxU32 = std::numeric_limits<std::uint32_t>::max();
    constexpr std::uint64_t kMaxU64 = std::numeric_limits<std::uint64_t>::max();
    auto header = read(0, kHeaderBytes);
    if (!header) {
        return header.error();
    }
    if (header.value().size() != kHeaderBytes) {
        return bad_file("its header was cut short");
    }
    if (!std::equal(kMagic.begin(), kMagic.end(), header.value().begin())) {
        return bad_file("it doesn't start with SLCP");
    }
    Reader head(header.value());
    head.u32();
    const std::uint32_t version = head.u32();
    if (version != kLegacyVersion && version != kVersion) {
        return bad_file("version " + std::to_string(version) + " isn't supported");
    }
    const bool is_v2 = version == kVersion;
    const std::uint64_t cluster_entry_bytes = is_v2 ? kClusterIndexBytesV2 : kClusterIndexBytesV1;
    const std::uint64_t group_entry_bytes = is_v2 ? kGroupIndexBytesV2 : kGroupIndexBytesV1;

    const std::uint32_t index_bytes = head.u32();
    const std::uint32_t group_count = head.u32();
    const std::uint64_t data_start = kHeaderBytes + static_cast<std::uint64_t>(index_bytes);
    auto body = read(kHeaderBytes, index_bytes);
    if (!body) {
        return body.error();
    }
    if (body.value().size() != index_bytes) {
        return bad_file("its index was cut short");
    }
    Reader in(body.value());
    ClusterPageIndex out;
    out.version = version;
    ClusterHierarchy& hierarchy = out.hierarchy;
    const std::uint32_t cluster_count = in.u32();
    const std::uint64_t min_clusters_bytes =
        static_cast<std::uint64_t>(cluster_count) * cluster_entry_bytes;
    const std::uint64_t min_groups_bytes =
        static_cast<std::uint64_t>(group_count) * group_entry_bytes;
    if (index_bytes < kIndexFixedBytes || min_clusters_bytes > index_bytes - kIndexFixedBytes ||
        min_groups_bytes > index_bytes - kIndexFixedBytes - min_clusters_bytes) {
        return bad_file("more clusters or groups than its index holds");
    }
    const std::uint64_t source_triangles = in.u64();
    if (source_triangles > std::numeric_limits<std::size_t>::max()) {
        return bad_file("source triangle count overflows");
    }
    hierarchy.source_triangles = static_cast<std::size_t>(source_triangles);
    hierarchy.levels = in.i32();
    hierarchy.clusters.resize(cluster_count);
    out.index_counts.resize(cluster_count);
    out.vertex_counts.resize(cluster_count, 0);
    out.encoded_vertex_bytes.resize(cluster_count, 0);
    out.encoded_index_bytes.resize(cluster_count, 0);
    for (std::size_t c = 0; c < cluster_count; ++c) {
        Cluster& cluster = hierarchy.clusters[c];
        cluster.bounds = in.bounds();
        cluster.cone.apex = in.vec();
        cluster.cone.axis = in.vec();
        cluster.cone.cutoff = in.f32();
        cluster.refined = in.i32();
        cluster.group = in.i32();
        cluster.depth = in.i32();
        out.index_counts[c] = in.u32();
        if (is_v2) {
            out.vertex_counts[c] = in.u32();
            out.encoded_vertex_bytes[c] = in.u32();
            out.encoded_index_bytes[c] = in.u32();
        }
        if (cluster.refined < -1 || std::cmp_greater_equal(cluster.refined, group_count) ||
            (cluster.refined >= 0 && cluster.refined >= cluster.group) || cluster.group < 0 ||
            std::cmp_greater_equal(cluster.group, group_count) || out.index_counts[c] % 3 != 0) {
            return bad_file("cluster " + std::to_string(c) + " links a group it lacks");
        }
        if (is_v2) {
            const bool empty = out.index_counts[c] == 0;
            const bool invalid_empty =
                empty && (out.vertex_counts[c] != 0 || out.encoded_vertex_bytes[c] != 0 ||
                          out.encoded_index_bytes[c] != 0);
            const bool invalid_non_empty =
                !empty &&
                (out.vertex_counts[c] == 0 || out.vertex_counts[c] > out.index_counts[c] ||
                 out.encoded_vertex_bytes[c] == 0 || out.encoded_index_bytes[c] == 0);
            if (invalid_empty || invalid_non_empty) {
                return bad_file("cluster " + std::to_string(c) +
                                " has inconsistent vertex or encoded sizes");
            }
        }
    }

    struct PageRange {
        std::uint64_t start = 0;
        std::uint64_t end = 0;
    };
    std::vector<PageRange> ranges;
    ranges.reserve(group_count);
    std::vector<std::uint8_t> seen(cluster_count, 0);
    std::size_t seen_total = 0;

    hierarchy.groups.resize(group_count);
    out.pages.resize(group_count);
    for (std::size_t g = 0; g < group_count; ++g) {
        ClusterGroup& group = hierarchy.groups[g];
        group.simplified = in.bounds();
        group.depth = in.i32();
        const std::uint32_t count = in.u32();
        if (count > cluster_count) {
            return bad_file("group " + std::to_string(g) + " lists clusters it lacks");
        }
        std::uint64_t encoded_bytes = 0;
        std::uint64_t decoded_bytes = 0;
        for (std::uint32_t k = 0; k < count; ++k) {
            const std::uint32_t c = in.u32();
            if (c >= cluster_count || std::cmp_not_equal(hierarchy.clusters[c].group, g)) {
                return bad_file("group " + std::to_string(g) + " lists clusters it lacks");
            }
            if (seen[c] != 0) {
                return bad_file("cluster " + std::to_string(c) + " appears more than once");
            }
            seen[c] = 1;
            ++seen_total;
            group.clusters.push_back(c);
            if (is_v2) {
                const std::uint64_t c_encoded =
                    static_cast<std::uint64_t>(out.encoded_vertex_bytes[c]) +
                    static_cast<std::uint64_t>(out.encoded_index_bytes[c]);
                const std::uint64_t c_decoded =
                    (static_cast<std::uint64_t>(out.vertex_counts[c]) * sizeof(render::Vertex3D)) +
                    (static_cast<std::uint64_t>(out.index_counts[c]) * sizeof(std::uint32_t));
                if (c_encoded > kMaxU32 || encoded_bytes > kMaxU32 - c_encoded ||
                    c_decoded > kMaxU32 || decoded_bytes > kMaxU32 - c_decoded) {
                    return bad_file("group " + std::to_string(g) + "'s page size overflows");
                }
                encoded_bytes += c_encoded;
                decoded_bytes += c_decoded;
            } else {
                const std::uint64_t c_bytes =
                    static_cast<std::uint64_t>(out.index_counts[c]) * sizeof(std::uint32_t);
                if (c_bytes > kMaxU32 || encoded_bytes > kMaxU32 - c_bytes) {
                    return bad_file("group " + std::to_string(g) + "'s page size overflows");
                }
                encoded_bytes += c_bytes;
                decoded_bytes += c_bytes;
            }
        }
        out.pages[g].offset = in.u64();
        out.pages[g].bytes = in.u32();
        out.pages[g].decoded_bytes = is_v2 ? in.u32() : out.pages[g].bytes;
        if (encoded_bytes != out.pages[g].bytes || decoded_bytes != out.pages[g].decoded_bytes) {
            return bad_file("group " + std::to_string(g) + "'s page isn't its clusters' size");
        }
        if (out.pages[g].offset < data_start ||
            out.pages[g].offset > kMaxU64 - out.pages[g].bytes) {
            return bad_file("group " + std::to_string(g) + "'s page offset is invalid");
        }
        if (out.pages[g].bytes > 0) {
            ranges.push_back(
                {.start = out.pages[g].offset, .end = out.pages[g].offset + out.pages[g].bytes});
        }
    }
    if (seen_total != cluster_count) {
        return bad_file("some clusters are missing from every group");
    }
    if (in.short_read() || !in.done()) {
        return bad_file("its index isn't the size its header says");
    }
    std::ranges::sort(ranges, [](const PageRange& a, const PageRange& b) {
        return a.start < b.start || (a.start == b.start && a.end < b.end);
    });
    for (std::size_t i = 1; i < ranges.size(); ++i) {
        if (ranges[i - 1].end > ranges[i].start) {
            return bad_file("pages overlap");
        }
    }
    return out;
}

std::optional<std::size_t> bounded_integral_setting(const json::Value& value, std::size_t min_value,
                                                    std::size_t max_value) {
    if (!value.is_integral()) {
        return std::nullopt;
    }
    if (value.is_int()) {
        const std::int64_t signed_value = value.as_int();
        if (signed_value < 0) {
            return std::nullopt;
        }
        const auto unsigned_value = static_cast<std::uint64_t>(signed_value);
        if (unsigned_value < min_value) {
            return std::nullopt;
        }
        return unsigned_value > max_value ? max_value : static_cast<std::size_t>(unsigned_value);
    }
    const double number = value.as_double();
    if (!std::isfinite(number) || number < static_cast<double>(min_value)) {
        return std::nullopt;
    }
    constexpr double kTwoTo64 = 18446744073709551616.0;
    if (number >= kTwoTo64) {
        return max_value;
    }
    const auto unsigned_value = static_cast<std::uint64_t>(number);
    if (unsigned_value < min_value) {
        return std::nullopt;
    }
    return unsigned_value > max_value ? max_value : static_cast<std::size_t>(unsigned_value);
}

ClusterStreamingSettings cluster_streaming_settings(const json::Value& rendering) {
    constexpr std::size_t kMaxPoolKb = std::numeric_limits<std::size_t>::max() / 1024U;
    constexpr std::size_t kMaxPageLoads = std::numeric_limits<std::size_t>::max();
    ClusterStreamingSettings out;
    const json::Value* found = rendering.is_object() ? rendering.find("virtual_geometry") : nullptr;
    if (found == nullptr || !found->is_object()) {
        return out;
    }
    if (const json::Value* pool = found->find("streaming_pool_kb"); pool != nullptr) {
        if (const auto kb = bounded_integral_setting(*pool, 0U, kMaxPoolKb)) {
            out.pool_bytes = *kb * 1024U;
        }
    }
    if (const json::Value* loads = found->find("max_page_loads_per_frame"); loads != nullptr) {
        if (const auto count = bounded_integral_setting(*loads, 1U, kMaxPageLoads)) {
            out.max_page_loads = *count;
        }
    }
    return out;
}

Result<ClusterStreamer> ClusterStreamer::open(ClusterPageReader read,
                                              const ClusterStreamingSettings& settings) {
    auto index = read_cluster_page_index(read);
    if (!index) {
        return index.error();
    }
    ClusterStreamer out;
    out.read_ = std::move(read);
    out.settings_ = settings;
    out.index_ = std::move(index).value();
    const std::size_t groups = out.index_.hierarchy.groups.size();
    out.resident_.assign(groups, 0);
    out.used_.assign(groups, 0);
    out.coarser_.resize(groups);
    out.finer_.resize(groups);
    out.wanted_.assign(groups, kNotWanted);
    for (const Cluster& cluster : out.index_.hierarchy.clusters) {
        if (cluster.refined < 0) {
            continue;
        }
        const auto r = static_cast<std::uint32_t>(cluster.refined);
        const auto g = static_cast<std::uint32_t>(cluster.group);
        std::vector<std::uint32_t>& up = out.coarser_[r];
        if (std::ranges::find(up, g) == up.end()) {
            up.push_back(g);
            out.finer_[g].push_back(r);
        }
    }
    out.loads_left_ = std::numeric_limits<std::size_t>::max();
    for (std::size_t g = 0; g < groups; ++g) {
        if (out.coarser_[g].empty()) {
            if (auto loaded = out.load(g); !loaded) {
                return loaded.error();
            }
        }
    }
    out.stats_.loads = 0;
    return out;
}

std::vector<std::uint32_t> ClusterStreamer::select(const ClusterView& view) {
    const ClusterHierarchy& hierarchy = index_.hierarchy;
    std::vector<float> full;
    full.reserve(hierarchy.groups.size());
    for (const ClusterGroup& group : hierarchy.groups) {
        full.push_back(projected_error(group.simplified, view));
    }
    std::vector<std::uint32_t> chosen;
    for (std::size_t i = 0; i < hierarchy.clusters.size(); ++i) {
        const Cluster& cluster = hierarchy.clusters[i];
        const auto group = static_cast<std::size_t>(cluster.group);
        const bool too_fine_to_drop = resident_[group] != 0 && full[group] > view.threshold;
        const bool coarse_enough =
            cluster.refined < 0 || resident_[static_cast<std::size_t>(cluster.refined)] == 0 ||
            full[static_cast<std::size_t>(cluster.refined)] <= view.threshold;
        if (too_fine_to_drop && coarse_enough) {
            chosen.push_back(static_cast<std::uint32_t>(i));
            used_[group] = tick_;
        }
        const bool wanted = full[group] > view.threshold &&
                            (cluster.refined < 0 ||
                             full[static_cast<std::size_t>(cluster.refined)] <= view.threshold);
        if (wanted && resident_[group] == 0) {
            wanted_[group] = std::max(wanted_[group], full[group]);
        }
    }
    return chosen;
}

Result<void> ClusterStreamer::load(std::size_t group) {
    if (resident_[group] != 0) {
        return {};
    }
    for (const std::uint32_t up : coarser_[group]) {
        if (resident_[up] == 0) {
            if (auto loaded = load(up); !loaded) {
                return loaded;
            }
            if (resident_[up] == 0) {
                return {};
            }
        }
        used_[up] = tick_;
    }
    if (loads_left_ == 0) {
        return {};
    }
    const ClusterPage& page = index_.pages[group];
    const std::size_t resident_add = page.decoded_bytes;
    if (settings_.pool_bytes > 0 && !coarser_[group].empty()) {
        if (resident_add > settings_.pool_bytes) {
            loads_left_ = 0;
            return {};
        }
        while (stats_.resident_bytes > settings_.pool_bytes - resident_add) {
            if (!evict_one()) {
                loads_left_ = 0;
                return {};
            }
        }
    }
    auto bytes = read_(page.offset, page.bytes);
    if (!bytes) {
        return bytes.error();
    }
    if (bytes.value().size() != page.bytes) {
        return bad_file("group " + std::to_string(group) + "'s page was cut short");
    }
    const std::vector<std::uint8_t>& raw = bytes.value();
    const std::vector<std::uint32_t>& group_clusters = index_.hierarchy.groups[group].clusters;
    if (index_.version == kVersion) {
        std::vector<std::vector<render::Vertex3D>> decoded_vertices(group_clusters.size());
        std::vector<std::vector<std::uint32_t>> decoded_indices(group_clusters.size());
        std::size_t cursor = 0;
        for (std::size_t k = 0; k < group_clusters.size(); ++k) {
            const std::uint32_t c = group_clusters[k];
            const std::uint32_t vcount = index_.vertex_counts[c];
            const std::uint32_t icount = index_.index_counts[c];
            const std::uint32_t evbytes = index_.encoded_vertex_bytes[c];
            const std::uint32_t eibytes = index_.encoded_index_bytes[c];
            if (cursor > raw.size() || evbytes > raw.size() - cursor ||
                eibytes > raw.size() - cursor - evbytes) {
                return bad_file("group " + std::to_string(group) + "'s page was cut short");
            }
            if (evbytes > 0) {
                decoded_vertices[k].resize(vcount);
                if (meshopt_decodeVertexBuffer(decoded_vertices[k].data(), vcount,
                                               sizeof(render::Vertex3D), raw.data() + cursor,
                                               evbytes) != 0) {
                    return bad_file("group " + std::to_string(group) +
                                    "'s vertices failed to decode");
                }
                cursor += evbytes;
            }
            if (eibytes > 0) {
                decoded_indices[k].resize(icount);
                if (meshopt_decodeIndexBuffer(decoded_indices[k].data(), icount,
                                              raw.data() + cursor, eibytes) != 0) {
                    return bad_file("group " + std::to_string(group) +
                                    "'s indices failed to decode");
                }
                cursor += eibytes;
                for (const std::uint32_t idx : decoded_indices[k]) {
                    if (idx >= vcount) {
                        return bad_file("group " + std::to_string(group) +
                                        " has an out-of-range vertex index");
                    }
                }
            }
        }
        if (cursor != raw.size()) {
            return bad_file("group " + std::to_string(group) + "'s page has trailing bytes");
        }
        for (std::size_t k = 0; k < group_clusters.size(); ++k) {
            Cluster& cluster = index_.hierarchy.clusters[group_clusters[k]];
            cluster.vertices = std::move(decoded_vertices[k]);
            cluster.indices = std::move(decoded_indices[k]);
        }
    } else {
        Reader in(raw);
        for (const std::uint32_t c : group_clusters) {
            std::vector<std::uint32_t>& indices = index_.hierarchy.clusters[c].indices;
            indices.resize(index_.index_counts[c]);
            for (std::uint32_t& i : indices) {
                i = in.u32();
            }
        }
        if (in.short_read() || !in.done()) {
            return bad_file("group " + std::to_string(group) + "'s page was cut short");
        }
    }
    resident_[group] = 1;
    used_[group] = tick_;
    stats_.resident_bytes += page.decoded_bytes;
    stats_.compressed_bytes += page.bytes;
    ++stats_.resident_pages;
    ++stats_.loads;
    --loads_left_;
    return {};
}

bool ClusterStreamer::evict_one() {
    std::size_t best = index_.pages.size();
    for (std::size_t g = 0; g < index_.pages.size(); ++g) {
        if (resident_[g] == 0 || coarser_[g].empty() || used_[g] >= tick_ ||
            std::ranges::any_of(finer_[g], [&](std::uint32_t f) { return resident_[f] != 0; })) {
            continue;
        }
        if (best == index_.pages.size() || used_[g] < used_[best] ||
            (used_[g] == used_[best] &&
             index_.hierarchy.groups[g].depth <= index_.hierarchy.groups[best].depth)) {
            best = g;
        }
    }
    if (best == index_.pages.size()) {
        return false;
    }
    for (const std::uint32_t c : index_.hierarchy.groups[best].clusters) {
        std::vector<render::Vertex3D>().swap(index_.hierarchy.clusters[c].vertices);
        std::vector<std::uint32_t>().swap(index_.hierarchy.clusters[c].indices);
    }
    resident_[best] = 0;
    stats_.resident_bytes -= index_.pages[best].decoded_bytes;
    stats_.compressed_bytes -= index_.pages[best].bytes;
    --stats_.resident_pages;
    ++stats_.evictions;
    return true;
}

Result<void> ClusterStreamer::update() {
    std::vector<std::uint32_t> order;
    for (std::size_t g = 0; g < wanted_.size(); ++g) {
        if (wanted_[g] != kNotWanted) {
            order.push_back(static_cast<std::uint32_t>(g));
        }
    }
    std::ranges::stable_sort(
        order, [&](std::uint32_t a, std::uint32_t b) { return wanted_[a] > wanted_[b]; });
    loads_left_ = settings_.max_page_loads;
    Result<void> out;
    for (const std::uint32_t g : order) {
        if (loads_left_ == 0) {
            break;
        }
        if (auto loaded = load(g); !loaded) {
            out = loaded;
            break;
        }
    }
    if (settings_.pool_bytes > 0) {
        while (stats_.resident_bytes > settings_.pool_bytes) {
            if (!evict_one()) {
                break;
            }
        }
    }
    stats_.pending_pages = static_cast<std::size_t>(
        std::ranges::count_if(order, [&](std::uint32_t g) { return resident_[g] == 0; }));
    std::ranges::fill(wanted_, kNotWanted);
    ++tick_;
    return out;
}

ClusterStreamingStats ClusterStreamer::stats() const {
    return stats_;
}

}
