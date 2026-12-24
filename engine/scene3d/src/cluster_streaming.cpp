#include "slash/scene3d/cluster_streaming.hpp"

#include "slash/core/bits.hpp"
#include "slash/render/cluster_cull.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <limits>
#include <meshoptimizer.h>
#include <mutex>
#include <string>
#include <thread>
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

struct GroupGraph {
    std::vector<std::vector<std::uint32_t>> coarser;
    std::vector<std::vector<std::uint32_t>> finer;
};

GroupGraph build_group_graph(const ClusterHierarchy& hierarchy) {
    const std::size_t groups = hierarchy.groups.size();
    GroupGraph graph;
    graph.coarser.resize(groups);
    graph.finer.resize(groups);
    for (const Cluster& cluster : hierarchy.clusters) {
        if (cluster.refined < 0) {
            continue;
        }
        const auto r = static_cast<std::uint32_t>(cluster.refined);
        const auto g = static_cast<std::uint32_t>(cluster.group);
        std::vector<std::uint32_t>& up = graph.coarser[r];
        if (std::ranges::find(up, g) == up.end()) {
            up.push_back(g);
            graph.finer[g].push_back(r);
        }
    }
    return graph;
}

struct DecodedPage {
    std::vector<std::vector<render::Vertex3D>> vertices;
    std::vector<std::vector<std::uint32_t>> indices;
};

struct PageDecodeSpec {
    std::uint32_t version = 0;
    std::size_t group = 0;
    ClusterPage page;
    std::vector<std::uint32_t> clusters;
    std::vector<std::uint32_t> vertex_counts;
    std::vector<std::uint32_t> index_counts;
    std::vector<std::uint32_t> encoded_vertex_bytes;
    std::vector<std::uint32_t> encoded_index_bytes;
};

PageDecodeSpec make_decode_spec(const ClusterPageIndex& index, std::size_t group) {
    const std::vector<std::uint32_t>& group_clusters = index.hierarchy.groups[group].clusters;
    PageDecodeSpec spec;
    spec.version = index.version;
    spec.group = group;
    spec.page = index.pages[group];
    spec.clusters = group_clusters;
    spec.vertex_counts.reserve(group_clusters.size());
    spec.index_counts.reserve(group_clusters.size());
    spec.encoded_vertex_bytes.reserve(group_clusters.size());
    spec.encoded_index_bytes.reserve(group_clusters.size());
    for (const std::uint32_t c : group_clusters) {
        spec.vertex_counts.push_back(index.vertex_counts[c]);
        spec.index_counts.push_back(index.index_counts[c]);
        spec.encoded_vertex_bytes.push_back(index.encoded_vertex_bytes[c]);
        spec.encoded_index_bytes.push_back(index.encoded_index_bytes[c]);
    }
    return spec;
}

Result<DecodedPage> decode_page_bytes(const PageDecodeSpec& spec,
                                      const std::vector<std::uint8_t>& raw) {
    if (raw.size() != spec.page.bytes) {
        return bad_file("group " + std::to_string(spec.group) + "'s page was cut short");
    }
    DecodedPage decoded;
    const std::size_t count = spec.clusters.size();
    decoded.vertices.resize(count);
    decoded.indices.resize(count);
    if (spec.version == kVersion) {
        std::size_t cursor = 0;
        for (std::size_t k = 0; k < count; ++k) {
            const std::uint32_t vcount = spec.vertex_counts[k];
            const std::uint32_t icount = spec.index_counts[k];
            const std::uint32_t evbytes = spec.encoded_vertex_bytes[k];
            const std::uint32_t eibytes = spec.encoded_index_bytes[k];
            if (cursor > raw.size() || evbytes > raw.size() - cursor ||
                eibytes > raw.size() - cursor - evbytes) {
                return bad_file("group " + std::to_string(spec.group) + "'s page was cut short");
            }
            if (evbytes > 0) {
                decoded.vertices[k].resize(vcount);
                if (meshopt_decodeVertexBuffer(decoded.vertices[k].data(), vcount,
                                               sizeof(render::Vertex3D), raw.data() + cursor,
                                               evbytes) != 0) {
                    return bad_file("group " + std::to_string(spec.group) +
                                    "'s vertices failed to decode");
                }
                cursor += evbytes;
            }
            if (eibytes > 0) {
                decoded.indices[k].resize(icount);
                if (meshopt_decodeIndexBuffer(decoded.indices[k].data(), icount,
                                              raw.data() + cursor, eibytes) != 0) {
                    return bad_file("group " + std::to_string(spec.group) +
                                    "'s indices failed to decode");
                }
                cursor += eibytes;
                for (const std::uint32_t idx : decoded.indices[k]) {
                    if (idx >= vcount) {
                        return bad_file("group " + std::to_string(spec.group) +
                                        " has an out-of-range vertex index");
                    }
                }
            }
        }
        if (cursor != raw.size()) {
            return bad_file("group " + std::to_string(spec.group) + "'s page has trailing bytes");
        }
    } else {
        Reader in(raw);
        for (std::size_t k = 0; k < count; ++k) {
            decoded.indices[k].resize(spec.index_counts[k]);
            for (std::uint32_t& idx : decoded.indices[k]) {
                idx = in.u32();
            }
        }
        if (in.short_read() || !in.done()) {
            return bad_file("group " + std::to_string(spec.group) + "'s page was cut short");
        }
    }
    return decoded;
}

void publish_page(ClusterPageIndex& index, std::size_t group, const DecodedPage& decoded) {
    const std::vector<std::uint32_t>& group_clusters = index.hierarchy.groups[group].clusters;
    for (std::size_t k = 0; k < group_clusters.size(); ++k) {
        Cluster& cluster = index.hierarchy.clusters[group_clusters[k]];
        if (index.version == kVersion) {
            cluster.vertices = decoded.vertices[k];
        }
        cluster.indices = decoded.indices[k];
    }
}

void evict_group_storage(ClusterPageIndex& index, std::size_t group) {
    for (const std::uint32_t c : index.hierarchy.groups[group].clusters) {
        std::vector<render::Vertex3D>().swap(index.hierarchy.clusters[c].vertices);
        std::vector<std::uint32_t>().swap(index.hierarchy.clusters[c].indices);
    }
}

std::uint32_t ratio_priority_from_error(float proj_error, float threshold, float raw_error) {
    if (!(raw_error < 3.4e38F) || !std::isfinite(proj_error)) {
        return render::kClusterFeedbackMaxPriority;
    }
    if (!(threshold > 0.0F) || !std::isfinite(threshold)) {
        return render::kClusterFeedbackMaxPriority - 1U;
    }
    const double ratio = static_cast<double>(proj_error) / static_cast<double>(threshold);
    if (!(ratio > 0.0) || !std::isfinite(ratio)) {
        return 1U;
    }
    int exp = 0;
    const double mant = std::frexp(ratio, &exp);
    const double norm = mant * 2.0;
    const int unbiased = exp - 1;
    const int biased = std::clamp(unbiased + 64, 0, 1022);
    const auto frac = static_cast<std::uint32_t>(
        std::clamp(std::floor((norm - 1.0) * 1048576.0), 0.0, 1048575.0));
    const std::uint32_t packed = (static_cast<std::uint32_t>(biased) << 20U) | frac;
    return std::clamp(packed, 1U, render::kClusterFeedbackMaxPriority - 2U);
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
    if (const json::Value* async = found->find("async_reads");
        async != nullptr && async->is_bool()) {
        out.async_reads = async->as_bool();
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

struct ClusterStreamPool::Surface {
    ClusterStreamSurfaceId id = ClusterStreamSurfaceId::None;
    std::uint64_t generation = 0;
    ClusterPageReader read;
    ClusterPageIndex index;
    std::vector<std::uint8_t> resident;
    std::vector<std::uint8_t> in_flight;
    std::vector<std::uint64_t> used;
    std::vector<std::uint32_t> wanted;
    std::vector<std::uint32_t> effective;
    std::vector<std::vector<std::uint32_t>> coarser;
    std::vector<std::vector<std::uint32_t>> finer;
    std::uint64_t residency_revision = 1;
};

struct ClusterStreamPool::AsyncResult {
    ClusterStreamSurfaceId surface_id = ClusterStreamSurfaceId::None;
    std::uint64_t surface_gen = 0;
    std::size_t group = 0;
    std::uint32_t priority = 0;
    int depth = 0;
    Result<DecodedPage> decoded;
};

namespace {

struct AsyncRequest {
    ClusterStreamSurfaceId surface_id = ClusterStreamSurfaceId::None;
    std::uint64_t surface_gen = 0;
    std::uint32_t priority = 0;
    int depth = 0;
    ClusterPageReader read;
    PageDecodeSpec spec;
};

}

struct ClusterStreamPool::AsyncState {
    std::mutex mutex;
    std::condition_variable cv;
    std::condition_variable idle_cv;
    std::thread thread;
    bool started = false;
    bool stop = false;
    std::size_t active = 0;
    std::deque<AsyncRequest> queue;
    std::vector<AsyncResult> completed;
};

ClusterStreamPool::ClusterStreamPool(const ClusterStreamingSettings& settings)
    : settings_(settings), async_(std::make_unique<AsyncState>()) {}

ClusterStreamPool::~ClusterStreamPool() {
    stop_worker();
}

void ClusterStreamPool::ensure_worker_started() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    return;
#else
    if (async_->started) {
        return;
    }
    async_->started = true;
    async_->stop = false;
    AsyncState* state = async_.get();
    async_->thread = std::thread([state] {
        for (;;) {
            AsyncRequest req;
            {
                std::unique_lock<std::mutex> lock(state->mutex);
                state->cv.wait(lock, [state] { return state->stop || !state->queue.empty(); });
                if (state->stop && state->queue.empty()) {
                    return;
                }
                req = std::move(state->queue.front());
                state->queue.pop_front();
                ++state->active;
            }
            Result<DecodedPage> decoded = bad_file("page read failed");
            auto bytes = req.read(req.spec.page.offset, req.spec.page.bytes);
            if (!bytes) {
                decoded = bytes.error();
            } else {
                decoded = decode_page_bytes(req.spec, bytes.value());
            }
            {
                const std::lock_guard<std::mutex> lock(state->mutex);
                state->completed.push_back(AsyncResult{.surface_id = req.surface_id,
                                                       .surface_gen = req.surface_gen,
                                                       .group = req.spec.group,
                                                       .priority = req.priority,
                                                       .depth = req.depth,
                                                       .decoded = std::move(decoded)});
                --state->active;
                if (state->queue.empty() && state->active == 0) {
                    state->idle_cv.notify_all();
                }
            }
        }
    });
#endif
}

void ClusterStreamPool::wait_for_worker_idle() {
    if (async_ && async_->started) {
        std::unique_lock<std::mutex> lock(async_->mutex);
        async_->idle_cv.wait(lock, [this] { return async_->queue.empty() && async_->active == 0; });
    }
}

void ClusterStreamPool::refresh_pending_pages() {
    std::size_t pending = 0;
    std::erase_if(pending_refs_, [&](const PendingRef& ref) {
        const auto it = std::ranges::find_if(surfaces_, [&](const std::unique_ptr<Surface>& s) {
            return s->id == ref.surface_id && s->generation == ref.surface_gen;
        });
        if (it == surfaces_.end() || ref.group >= (*it)->resident.size() ||
            (*it)->resident[ref.group] != 0) {
            return true;
        }
        ++pending;
        return false;
    });
    stats_.pending_pages = pending;
}

void ClusterStreamPool::stop_worker() {
    if (!async_ || !async_->started) {
        return;
    }
    {
        const std::lock_guard<std::mutex> lock(async_->mutex);
        async_->stop = true;
        async_->queue.clear();
    }
    async_->cv.notify_all();
    if (async_->thread.joinable()) {
        async_->thread.join();
    }
    async_->started = false;
    async_->completed.clear();
}

Result<ClusterStreamSurfaceId> ClusterStreamPool::add_surface(ClusterPageReader read) {
    auto index = read_cluster_page_index(read);
    if (!index) {
        return index.error();
    }
    auto surface = std::make_unique<Surface>();
    surface->id = static_cast<ClusterStreamSurfaceId>(next_surface_id_++);
    surface->generation = next_surface_gen_++;
    surface->read = std::move(read);
    surface->index = std::move(index).value();
    const std::size_t groups = surface->index.hierarchy.groups.size();
    surface->resident.assign(groups, 0);
    surface->in_flight.assign(groups, 0);
    surface->used.assign(groups, 0);
    surface->wanted.assign(groups, 0);
    GroupGraph graph = build_group_graph(surface->index.hierarchy);
    surface->coarser = std::move(graph.coarser);
    surface->finer = std::move(graph.finer);

    std::size_t root_decoded_sum = 0;
    std::size_t root_compressed_sum = 0;
    std::size_t root_count = 0;
    constexpr std::size_t kMaxSize = std::numeric_limits<std::size_t>::max();
    for (std::size_t g = 0; g < groups; ++g) {
        if (!surface->coarser[g].empty()) {
            continue;
        }
        const ClusterPage& page = surface->index.pages[g];
        if (page.decoded_bytes > kMaxSize - stats_.resident_bytes ||
            page.decoded_bytes > kMaxSize - stats_.resident_bytes - root_decoded_sum ||
            page.bytes > kMaxSize - stats_.compressed_bytes ||
            page.bytes > kMaxSize - stats_.compressed_bytes - root_compressed_sum) {
            return bad_file("resident byte count overflows");
        }
        const PageDecodeSpec spec = make_decode_spec(surface->index, g);
        auto bytes = surface->read(page.offset, page.bytes);
        if (!bytes) {
            return bytes.error();
        }
        auto decoded = decode_page_bytes(spec, bytes.value());
        if (!decoded) {
            return decoded.error();
        }
        publish_page(surface->index, g, decoded.value());
        surface->resident[g] = 1;
        surface->used[g] = tick_;
        root_decoded_sum += page.decoded_bytes;
        root_compressed_sum += page.bytes;
        ++root_count;
    }

    stats_.resident_bytes += root_decoded_sum;
    stats_.compressed_bytes += root_compressed_sum;
    stats_.resident_pages += root_count;
    const ClusterStreamSurfaceId id = surface->id;
    surfaces_.push_back(std::move(surface));
    return id;
}

void ClusterStreamPool::remove_surface(ClusterStreamSurfaceId id) {
    const auto it = std::ranges::find_if(
        surfaces_, [id](const std::unique_ptr<Surface>& s) { return s->id == id; });
    if (it == surfaces_.end()) {
        return;
    }
    Surface& surface = **it;
    std::size_t removed_in_flight = 0;
    std::size_t removed_in_flight_bytes = 0;
    const auto clear_in_flight = [&](std::size_t g) {
        if (g < surface.in_flight.size() && surface.in_flight[g] != 0) {
            surface.in_flight[g] = 0;
            ++removed_in_flight;
            if (!surface.coarser[g].empty()) {
                removed_in_flight_bytes += surface.index.pages[g].decoded_bytes;
            }
        }
    };
    if (async_) {
        const std::lock_guard<std::mutex> lock(async_->mutex);
        std::erase_if(async_->queue, [&](const AsyncRequest& req) {
            if (req.surface_id == id) {
                clear_in_flight(req.spec.group);
                return true;
            }
            return false;
        });
        std::erase_if(async_->completed, [&](const AsyncResult& res) {
            if (res.surface_id == id) {
                clear_in_flight(res.group);
                return true;
            }
            return false;
        });
        if (async_->queue.empty() && async_->active == 0) {
            async_->idle_cv.notify_all();
        }
    }
    for (std::size_t g = 0; g < surface.resident.size(); ++g) {
        clear_in_flight(g);
        if (surface.resident[g] != 0) {
            evict_group_storage(surface.index, g);
            surface.resident[g] = 0;
            stats_.resident_bytes -= surface.index.pages[g].decoded_bytes;
            stats_.compressed_bytes -= surface.index.pages[g].bytes;
            --stats_.resident_pages;
        }
    }
    stats_.in_flight_pages = removed_in_flight <= stats_.in_flight_pages
                                 ? stats_.in_flight_pages - removed_in_flight
                                 : 0;
    in_flight_bytes_ = removed_in_flight_bytes <= in_flight_bytes_
                           ? in_flight_bytes_ - removed_in_flight_bytes
                           : 0;
    surfaces_.erase(it);
    refresh_pending_pages();
}

void ClusterStreamPool::set_settings(const ClusterStreamingSettings& settings) {
    if (settings_.async_reads && !settings.async_reads) {
        wait_for_worker_idle();
    }
    settings_ = settings;
}

std::vector<std::uint32_t> ClusterStreamPool::select(ClusterStreamSurfaceId id,
                                                     const ClusterView& view) {
    const auto it = std::ranges::find_if(
        surfaces_, [id](const std::unique_ptr<Surface>& s) { return s->id == id; });
    if (it == surfaces_.end()) {
        return {};
    }
    Surface& surface = **it;
    const ClusterHierarchy& hierarchy = surface.index.hierarchy;
    std::vector<float> full;
    full.reserve(hierarchy.groups.size());
    for (const ClusterGroup& group : hierarchy.groups) {
        full.push_back(projected_error(group.simplified, view));
    }
    std::vector<std::uint32_t> chosen;
    for (std::size_t i = 0; i < hierarchy.clusters.size(); ++i) {
        const Cluster& cluster = hierarchy.clusters[i];
        const auto group = static_cast<std::size_t>(cluster.group);
        const bool too_fine_to_drop = surface.resident[group] != 0 && full[group] > view.threshold;
        const bool coarse_enough =
            cluster.refined < 0 ||
            surface.resident[static_cast<std::size_t>(cluster.refined)] == 0 ||
            full[static_cast<std::size_t>(cluster.refined)] <= view.threshold;
        if (too_fine_to_drop && coarse_enough) {
            chosen.push_back(static_cast<std::uint32_t>(i));
            surface.used[group] = tick_;
        }
        const bool wanted = full[group] > view.threshold &&
                            (cluster.refined < 0 ||
                             full[static_cast<std::size_t>(cluster.refined)] <= view.threshold);
        if (wanted && surface.resident[group] == 0) {
            const std::uint32_t prio = ratio_priority_from_error(
                full[group], view.threshold, hierarchy.groups[group].simplified.error);
            surface.wanted[group] = std::max(surface.wanted[group], prio);
        }
    }
    return chosen;
}

void ClusterStreamPool::apply_feedback(ClusterStreamSurfaceId id,
                                       std::span<const std::uint32_t> feedback) {
    const auto it = std::ranges::find_if(
        surfaces_, [id](const std::unique_ptr<Surface>& s) { return s->id == id; });
    if (it == surfaces_.end()) {
        return;
    }
    Surface& surface = **it;
    const ClusterHierarchy& hierarchy = surface.index.hierarchy;
    if (feedback.size() != hierarchy.groups.size()) {
        return;
    }
    const auto raw_not_fine = [&](std::size_t g) {
        return (feedback[g] & (render::kClusterFeedbackUsed | render::kClusterFeedbackWanted)) !=
               0U;
    };
    for (const Cluster& cluster : hierarchy.clusters) {
        const auto group = static_cast<std::size_t>(cluster.group);
        const bool g_not_fine = raw_not_fine(group);
        const bool refined_fine_or_missing =
            cluster.refined < 0 ||
            surface.resident[static_cast<std::size_t>(cluster.refined)] == 0 ||
            !raw_not_fine(static_cast<std::size_t>(cluster.refined));
        if (surface.resident[group] != 0 && g_not_fine && refined_fine_or_missing) {
            surface.used[group] = tick_;
        }
        const bool refined_raw_fine =
            cluster.refined < 0 || !raw_not_fine(static_cast<std::size_t>(cluster.refined));
        if (surface.resident[group] == 0 &&
            (feedback[group] & render::kClusterFeedbackWanted) != 0U && refined_raw_fine) {
            std::uint32_t prio = feedback[group] >> render::kClusterFeedbackPriorityShift;
            if (prio == 0U) {
                prio = 1U;
            }
            surface.wanted[group] = std::max(surface.wanted[group], prio);
        }
    }
}

bool ClusterStreamPool::has_in_flight_child(const Surface& surface, std::size_t group) const {
    return std::ranges::any_of(surface.finer[group],
                               [&](std::uint32_t f) { return surface.in_flight[f] != 0; });
}

bool ClusterStreamPool::parents_resident(const Surface& surface, std::size_t group) const {
    return std::ranges::all_of(surface.coarser[group],
                               [&](std::uint32_t up) { return surface.resident[up] != 0; });
}

bool ClusterStreamPool::parents_in_flight(const Surface& surface, std::size_t group) const {
    return std::ranges::any_of(surface.coarser[group],
                               [&](std::uint32_t up) { return surface.in_flight[up] != 0; });
}

void ClusterStreamPool::mark_ancestors_used(Surface& surface, std::size_t group) const {
    std::vector<std::uint32_t> stack = surface.coarser[group];
    while (!stack.empty()) {
        const std::uint32_t up = stack.back();
        stack.pop_back();
        if (surface.used[up] == tick_) {
            continue;
        }
        surface.used[up] = tick_;
        for (const std::uint32_t next : surface.coarser[up]) {
            if (surface.used[next] != tick_) {
                stack.push_back(next);
            }
        }
    }
}

bool ClusterStreamPool::evict_one_global() {
    Surface* best_surface = nullptr;
    std::size_t best_group = 0;
    for (const auto& ptr : surfaces_) {
        Surface& surface = *ptr;
        for (std::size_t g = 0; g < surface.index.pages.size(); ++g) {
            if (surface.resident[g] == 0 || surface.coarser[g].empty() ||
                surface.used[g] >= tick_ || has_in_flight_child(surface, g) ||
                std::ranges::any_of(surface.finer[g],
                                    [&](std::uint32_t f) { return surface.resident[f] != 0; })) {
                continue;
            }
            if (best_surface == nullptr) {
                best_surface = &surface;
                best_group = g;
                continue;
            }
            const std::uint64_t g_used = surface.used[g];
            const std::uint64_t b_used = best_surface->used[best_group];
            if (g_used != b_used) {
                if (g_used < b_used) {
                    best_surface = &surface;
                    best_group = g;
                }
                continue;
            }
            const ClusterGroup& cg = surface.index.hierarchy.groups[g];
            const ClusterGroup& cb = best_surface->index.hierarchy.groups[best_group];
            if (cg.simplified.error != cb.simplified.error) {
                if (cg.simplified.error < cb.simplified.error) {
                    best_surface = &surface;
                    best_group = g;
                }
                continue;
            }
            if (cg.depth != cb.depth) {
                if (cg.depth < cb.depth) {
                    best_surface = &surface;
                    best_group = g;
                }
                continue;
            }
            if (static_cast<std::uint32_t>(surface.id) <
                    static_cast<std::uint32_t>(best_surface->id) ||
                (surface.id == best_surface->id && g < best_group)) {
                best_surface = &surface;
                best_group = g;
            }
        }
    }
    if (best_surface == nullptr) {
        return false;
    }
    evict_group_storage(best_surface->index, best_group);
    best_surface->resident[best_group] = 0;
    stats_.resident_bytes -= best_surface->index.pages[best_group].decoded_bytes;
    stats_.compressed_bytes -= best_surface->index.pages[best_group].bytes;
    --stats_.resident_pages;
    ++stats_.evictions;
    ++best_surface->residency_revision;
    return true;
}

void ClusterStreamPool::trim_to_budget() {
    if (settings_.pool_bytes == 0) {
        return;
    }
    while (stats_.resident_bytes > settings_.pool_bytes) {
        if (!evict_one_global()) {
            break;
        }
    }
}

Result<void> ClusterStreamPool::publish_result(const AsyncResult& result) {
    const auto it = std::ranges::find_if(surfaces_, [&](const std::unique_ptr<Surface>& s) {
        return s->id == result.surface_id && s->generation == result.surface_gen;
    });
    if (it == surfaces_.end()) {
        return {};
    }
    Surface& surface = **it;
    if (result.group >= surface.resident.size()) {
        return {};
    }
    if (surface.in_flight[result.group] != 0) {
        surface.in_flight[result.group] = 0;
        if (stats_.in_flight_pages > 0) {
            --stats_.in_flight_pages;
        }
        if (!surface.coarser[result.group].empty()) {
            const std::size_t page_bytes = surface.index.pages[result.group].decoded_bytes;
            in_flight_bytes_ = page_bytes <= in_flight_bytes_ ? in_flight_bytes_ - page_bytes : 0;
        }
    }
    if (!result.decoded) {
        return result.decoded.error();
    }
    if (surface.resident[result.group] != 0) {
        return {};
    }
    if (!parents_resident(surface, result.group)) {
        return {};
    }
    const ClusterPage& page = surface.index.pages[result.group];
    const std::size_t resident_add = page.decoded_bytes;
    constexpr std::size_t kMaxSize = std::numeric_limits<std::size_t>::max();
    if (settings_.pool_bytes > 0 && !surface.coarser[result.group].empty()) {
        if (resident_add > settings_.pool_bytes) {
            return {};
        }
        while (stats_.resident_bytes > settings_.pool_bytes - resident_add) {
            if (!evict_one_global()) {
                return {};
            }
        }
    }
    if (resident_add > kMaxSize - stats_.resident_bytes ||
        page.bytes > kMaxSize - stats_.compressed_bytes) {
        return bad_file("resident byte count overflows");
    }
    mark_ancestors_used(surface, result.group);
    publish_page(surface.index, result.group, result.decoded.value());
    surface.resident[result.group] = 1;
    surface.used[result.group] = tick_;
    stats_.resident_bytes += resident_add;
    stats_.compressed_bytes += page.bytes;
    ++stats_.resident_pages;
    ++stats_.loads;
    ++surface.residency_revision;
    return {};
}

Result<void> ClusterStreamPool::drain_completed() {
    std::vector<AsyncResult> batch;
    if (async_) {
        const std::lock_guard<std::mutex> lock(async_->mutex);
        if (!async_->completed.empty()) {
            batch.swap(async_->completed);
        }
    }
    if (batch.empty()) {
        return {};
    }
    std::ranges::sort(batch, [](const AsyncResult& a, const AsyncResult& b) {
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        if (a.depth != b.depth) {
            return a.depth > b.depth;
        }
        if (a.surface_id != b.surface_id) {
            return static_cast<std::uint32_t>(a.surface_id) <
                   static_cast<std::uint32_t>(b.surface_id);
        }
        return a.group < b.group;
    });
    Result<void> first_error;
    for (const AsyncResult& res : batch) {
        if (auto pub = publish_result(res); !pub && first_error.ok()) {
            first_error = pub;
        }
    }
    refresh_pending_pages();
    return first_error;
}

Result<void> ClusterStreamPool::update() {
    const bool use_async =
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
        false;
#else
        settings_.async_reads;
#endif
    if (!use_async) {
        wait_for_worker_idle();
    }
    Result<void> out = drain_completed();

    struct Candidate {
        Surface* surface = nullptr;
        std::size_t group = 0;
        std::uint32_t priority = 0;
        int depth = 0;
    };
    std::vector<Candidate> candidates;
    std::vector<std::pair<Surface*, std::size_t>> requested;

    for (const auto& ptr : surfaces_) {
        Surface& surface = *ptr;
        const std::size_t groups = surface.wanted.size();
        std::vector<std::uint32_t> effective(groups, 0);
        for (std::size_t g = 0; g < groups; ++g) {
            if (surface.wanted[g] == 0 || surface.resident[g] != 0) {
                continue;
            }
            requested.emplace_back(&surface, g);
            const std::uint32_t prio = surface.wanted[g];
            std::vector<std::size_t> stack{g};
            while (!stack.empty()) {
                const std::size_t cur = stack.back();
                stack.pop_back();
                if (surface.resident[cur] != 0) {
                    surface.used[cur] = tick_;
                    continue;
                }
                if (prio <= effective[cur]) {
                    continue;
                }
                effective[cur] = prio;
                for (const std::uint32_t up : surface.coarser[cur]) {
                    if (surface.resident[up] != 0) {
                        surface.used[up] = tick_;
                    } else {
                        stack.push_back(up);
                    }
                }
            }
        }
        surface.effective = std::move(effective);
        for (std::size_t g = 0; g < groups; ++g) {
            if (surface.in_flight[g] != 0 && surface.resident[g] == 0) {
                mark_ancestors_used(surface, g);
            }
            if (surface.effective[g] == 0 || surface.resident[g] != 0 ||
                surface.in_flight[g] != 0) {
                continue;
            }
            if (!parents_resident(surface, g) || parents_in_flight(surface, g)) {
                continue;
            }
            candidates.push_back({.surface = &surface,
                                  .group = g,
                                  .priority = surface.effective[g],
                                  .depth = surface.index.hierarchy.groups[g].depth});
        }
    }

    const auto candidate_better = [](const Candidate& a, const Candidate& b) {
        if (a.priority != b.priority) {
            return a.priority > b.priority;
        }
        if (a.depth != b.depth) {
            return a.depth > b.depth;
        }
        if (a.surface->id != b.surface->id) {
            return static_cast<std::uint32_t>(a.surface->id) <
                   static_cast<std::uint32_t>(b.surface->id);
        }
        return a.group < b.group;
    };
    std::ranges::sort(candidates, candidate_better);

    std::size_t loads_left = settings_.max_page_loads;
    constexpr std::size_t kMaxSize = std::numeric_limits<std::size_t>::max();

    if (use_async) {
        for (const Candidate& cand : candidates) {
            if (loads_left == 0) {
                break;
            }
            Surface& surface = *cand.surface;
            const std::size_t g = cand.group;
            if (surface.resident[g] != 0 || surface.in_flight[g] != 0 ||
                !parents_resident(surface, g)) {
                continue;
            }
            const ClusterPage& page = surface.index.pages[g];
            const bool is_non_root = !surface.coarser[g].empty();
            if (is_non_root) {
                const std::size_t resident_add = page.decoded_bytes;
                if (resident_add > kMaxSize - in_flight_bytes_) {
                    continue;
                }
                if (settings_.pool_bytes > 0 &&
                    (resident_add > settings_.pool_bytes ||
                     in_flight_bytes_ > settings_.pool_bytes - resident_add)) {
                    continue;
                }
            }
            ensure_worker_started();
            mark_ancestors_used(surface, g);
            surface.in_flight[g] = 1;
            ++stats_.in_flight_pages;
            if (is_non_root) {
                in_flight_bytes_ += page.decoded_bytes;
            }
            AsyncRequest req{.surface_id = surface.id,
                             .surface_gen = surface.generation,
                             .priority = cand.priority,
                             .depth = cand.depth,
                             .read = surface.read,
                             .spec = make_decode_spec(surface.index, g)};
            {
                const std::lock_guard<std::mutex> lock(async_->mutex);
                async_->queue.push_back(std::move(req));
            }
            async_->cv.notify_one();
            --loads_left;
        }
    } else {
        while (loads_left > 0 && !candidates.empty()) {
            const Candidate cand = candidates.front();
            candidates.erase(candidates.begin());
            Surface& surface = *cand.surface;
            const std::size_t g = cand.group;
            if (surface.resident[g] != 0 || surface.in_flight[g] != 0 ||
                !parents_resident(surface, g)) {
                continue;
            }
            const ClusterPage& page = surface.index.pages[g];
            const bool is_non_root = !surface.coarser[g].empty();
            if (settings_.pool_bytes > 0 && is_non_root) {
                const std::size_t resident_add = page.decoded_bytes;
                if (resident_add > settings_.pool_bytes) {
                    continue;
                }
                while (stats_.resident_bytes > settings_.pool_bytes - resident_add) {
                    if (!evict_one_global()) {
                        break;
                    }
                }
                if (stats_.resident_bytes > settings_.pool_bytes - resident_add) {
                    continue;
                }
            }
            const PageDecodeSpec spec = make_decode_spec(surface.index, g);
            auto bytes = surface.read(page.offset, page.bytes);
            if (!bytes) {
                if (out.ok()) {
                    out = bytes.error();
                }
                break;
            }
            auto decoded = decode_page_bytes(spec, bytes.value());
            if (!decoded) {
                if (out.ok()) {
                    out = decoded.error();
                }
                break;
            }
            const AsyncResult res{.surface_id = surface.id,
                                  .surface_gen = surface.generation,
                                  .group = g,
                                  .priority = cand.priority,
                                  .depth = cand.depth,
                                  .decoded = std::move(decoded)};
            if (auto pub = publish_result(res); !pub) {
                if (out.ok()) {
                    out = pub;
                }
                break;
            }
            --loads_left;
            if (loads_left > 0) {
                bool added = false;
                for (const std::uint32_t child : surface.finer[g]) {
                    if (surface.effective[child] == 0 || surface.resident[child] != 0 ||
                        surface.in_flight[child] != 0 || !parents_resident(surface, child) ||
                        parents_in_flight(surface, child)) {
                        continue;
                    }
                    candidates.push_back({.surface = &surface,
                                          .group = child,
                                          .priority = surface.effective[child],
                                          .depth = surface.index.hierarchy.groups[child].depth});
                    added = true;
                }
                if (added) {
                    std::ranges::sort(candidates, candidate_better);
                }
            }
        }
    }

    trim_to_budget();

    pending_refs_.clear();
    pending_refs_.reserve(requested.size());
    for (const auto& [surface, g] : requested) {
        if (surface->resident[g] == 0) {
            pending_refs_.push_back(
                {.surface_id = surface->id, .surface_gen = surface->generation, .group = g});
        }
    }
    stats_.pending_pages = pending_refs_.size();
    for (const auto& ptr : surfaces_) {
        std::ranges::fill(ptr->wanted, 0U);
    }
    ++tick_;
    return out;
}

Result<void> ClusterStreamPool::wait_idle() {
    wait_for_worker_idle();
    Result<void> out = drain_completed();
    trim_to_budget();
    refresh_pending_pages();
    return out;
}

const ClusterHierarchy* ClusterStreamPool::hierarchy(ClusterStreamSurfaceId id) const noexcept {
    const auto it = std::ranges::find_if(
        surfaces_, [id](const std::unique_ptr<Surface>& s) { return s->id == id; });
    return it == surfaces_.end() ? nullptr : &(*it)->index.hierarchy;
}

bool ClusterStreamPool::paged_vertices(ClusterStreamSurfaceId id) const noexcept {
    const auto it = std::ranges::find_if(
        surfaces_, [id](const std::unique_ptr<Surface>& s) { return s->id == id; });
    return it != surfaces_.end() && (*it)->index.version >= 2;
}

bool ClusterStreamPool::resident(ClusterStreamSurfaceId id, std::size_t group) const {
    const auto it = std::ranges::find_if(
        surfaces_, [id](const std::unique_ptr<Surface>& s) { return s->id == id; });
    if (it == surfaces_.end() || group >= (*it)->resident.size()) {
        return false;
    }
    return (*it)->resident[group] != 0;
}

std::uint64_t ClusterStreamPool::residency_revision(ClusterStreamSurfaceId id) const noexcept {
    const auto it = std::ranges::find_if(
        surfaces_, [id](const std::unique_ptr<Surface>& s) { return s->id == id; });
    return it == surfaces_.end() ? 0 : (*it)->residency_revision;
}

ClusterStreamingStats ClusterStreamPool::stats() const noexcept {
    return stats_;
}

}
