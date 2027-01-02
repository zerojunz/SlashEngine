#include "slash/core/jobs.hpp"
#include "slash/core/sha256.hpp"
#include "slash/render/pso_cache.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace slash;

namespace {

std::filesystem::path temp_cache_dir(const char* prefix) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::ostringstream tid;
    tid << std::this_thread::get_id();
    return std::filesystem::temp_directory_path() /
           (std::string(prefix) + "-" + std::to_string(stamp) + "-" + tid.str());
}

void write_u32_le(std::string& s, std::size_t pos, std::uint32_t v) {
    for (unsigned i = 0; i < 4U; ++i) {
        s[pos + i] = static_cast<char>((v >> (i * 8U)) & 0xFFU);
    }
}

void write_u64_le(std::string& s, std::size_t pos, std::uint64_t v) {
    for (unsigned i = 0; i < 8U; ++i) {
        s[pos + i] = static_cast<char>((v >> (i * 8U)) & 0xFFU);
    }
}

}

TEST_CASE("PsoCache roundtrips keys and blobs on disk and invalidates on fingerprint mismatch") {
    const std::filesystem::path dir = temp_cache_dir("slash_pso_cache");
    struct CleanDir {
        std::filesystem::path path;
        ~CleanDir() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } clean{dir};

    const render::PsoCacheFingerprint fp_metal{
        .backend = render::Backend::Metal,
        .driver = "Metal 3.2",
        .device_name = "Apple M5",
        .engine_version = 1U,
    };
    render::PsoCache writer(fp_metal, 1024U * 1024U);

    const render::PipelineKey k1{.pass = "mesh",
                                 .target = "rgba16f",
                                 .shader = "builtin",
                                 .kind = "",
                                 .cull = render::CullMode::Back,
                                 .blend = render::BlendMode::Mix,
                                 .blended = false,
                                 .clustered = true};
    const render::PipelineKey k2{.pass = "canvas",
                                 .target = "rgba8",
                                 .shader = "builtin",
                                 .kind = "sprite",
                                 .cull = render::CullMode::Disabled,
                                 .blend = render::BlendMode::Add,
                                 .blended = true,
                                 .clustered = false};
    writer.record_key(k1);
    writer.record_key(k1);
    writer.record_key(k2);

    const std::vector<std::uint8_t> blob_a{0x10U, 0x20U, 0x30U, 0x40U};
    const std::vector<std::uint8_t> blob_b{0xAAU, 0xBBU, 0xCCU};
    writer.put_blob("mesh:builtin:clustered", blob_a);
    writer.put_blob("canvas:sprite:add", blob_b);

    const std::string file = (dir / "pso.slpc").string();
    REQUIRE_MESSAGE(writer.save_file(file).ok(), "save_file should succeed");

    render::PsoCache reader(fp_metal, 1024U * 1024U);
    auto loaded = reader.load_file(file);
    REQUIRE_MESSAGE(loaded.ok(), loaded.error().message);
    CHECK(loaded.value());

    const auto keys = reader.keys();
    REQUIRE(keys.size() == 2U);
    CHECK(keys[0] == k1);
    CHECK(keys[1] == k2);

    const auto got_a = reader.get_blob("mesh:builtin:clustered");
    REQUIRE(got_a.has_value());
    CHECK(*got_a == blob_a);
    const auto got_missing = reader.get_blob("does_not_exist");
    CHECK_FALSE(got_missing.has_value());

    const render::PsoCacheStats st = reader.stats();
    CHECK(st.hits == 1U);
    CHECK(st.misses == 1U);
    CHECK(st.stored_blobs == 2U);
    CHECK(st.stored_keys == 2U);
    CHECK(st.bytes_used == blob_a.size() + blob_b.size());

    render::PsoCacheFingerprint fp_vulkan = fp_metal;
    fp_vulkan.backend = render::Backend::Vulkan;
    render::PsoCache wrong_driver(fp_vulkan);
    auto mismatched = wrong_driver.load_file(file);
    REQUIRE(mismatched.ok());
    CHECK_FALSE(mismatched.value());
    CHECK(wrong_driver.keys().empty());
}

TEST_CASE("PsoCache enforces unlimited and bounded budgets, overwrite/clear, and rejects bad "
          "containers") {
    {
        render::PsoCache unlimited({}, 0U);
        CHECK(unlimited.max_bytes() == 0U);
        const std::vector<std::uint8_t> big(256U, 7U);
        unlimited.put_blob("big", big);
        CHECK(unlimited.get_blob("big").has_value());
        CHECK(unlimited.stats().evictions == 0U);
        unlimited.set_max_bytes(64U);
        CHECK(unlimited.max_bytes() == 64U);
        CHECK_FALSE(unlimited.get_blob("big").has_value());
        CHECK(unlimited.stats().evictions == 1U);
    }

    render::PsoCache cache({}, 10U);
    const std::vector<std::uint8_t> b1(4U, 1U);
    const std::vector<std::uint8_t> b2(4U, 2U);
    const std::vector<std::uint8_t> b3(4U, 3U);

    cache.put_blob("k1", b1);
    cache.put_blob("k2", b2);
    REQUIRE(cache.get_blob("k1").has_value());
    cache.put_blob("k3", b3);

    CHECK(cache.get_blob("k1").has_value());
    CHECK_FALSE(cache.get_blob("k2").has_value());
    CHECK(cache.get_blob("k3").has_value());
    CHECK(cache.stats().evictions == 1U);
    CHECK(cache.stats().bytes_used == 8U);

    const std::vector<std::uint8_t> oversized(16U, 9U);
    cache.put_blob("k1", oversized);
    CHECK_FALSE(cache.get_blob("k1").has_value());
    CHECK(cache.stats().bytes_used == 4U);

    auto raw = cache.serialize();
    REQUIRE(raw.ok());
    std::string corrupted = raw.value();
    corrupted.back() ^= static_cast<char>(0xFFU);

    render::PsoCache verify({});
    CHECK_FALSE(verify.deserialize(corrupted).ok());
    CHECK_FALSE(verify.deserialize("BAD").ok());

    std::string wrong_version = raw.value();
    write_u32_le(wrong_version, 4U, 99U);
    auto ver_res = verify.deserialize(wrong_version);
    REQUIRE(ver_res.ok());
    CHECK_FALSE(ver_res.value());

    std::string trailing = raw.value();
    trailing.push_back('\0');
    CHECK_FALSE(verify.deserialize(trailing).ok());

    std::string forged = raw.value();
    const std::size_t header_size = 4U + 4U + 64U + 8U + 64U;
    std::string bad_payload(8U, '\0');
    write_u32_le(bad_payload, 0U, 500000U);
    forged.resize(header_size);
    write_u64_le(forged, 4U + 4U + 64U, bad_payload.size());
    const std::string forged_hash = sha256_hex(bad_payload);
    forged.replace(4U + 4U + 64U + 8U, 64U, forged_hash);
    forged.append(bad_payload);
    CHECK_FALSE(verify.deserialize(forged).ok());

    cache.clear();
    CHECK(cache.stats().stored_blobs == 0U);
    CHECK(cache.stats().bytes_used == 0U);
}

TEST_CASE("PsoPrewarmer handles Pool(0), nullptr, multi-threaded Pool, cancel, and null builder") {
    std::vector<render::PipelineKey> keys;
    for (int i = 0; i < 16; ++i) {
        keys.push_back(render::PipelineKey{
            .pass = "mesh",
            .target = "rgba16f",
            .shader = "shader_" + std::to_string(i),
            .clustered = (i % 2) == 0,
        });
    }

    {
        render::PsoPrewarmer prewarmer;
        prewarmer.start(keys, {}, nullptr, nullptr);
        CHECK(prewarmer.done());
        CHECK(prewarmer.progress().total == 0U);
        prewarmer.start({}, [](const render::PipelineKey&) -> Result<void> { return {}; });
        CHECK(prewarmer.done());
    }

    {
        render::PsoCache cache({});
        render::PsoPrewarmer prewarmer;
        jobs::Pool sync_pool(0);
        std::atomic<int> built{0};
        prewarmer.start(
            keys,
            [&](const render::PipelineKey&) -> Result<void> {
                built.fetch_add(1, std::memory_order_relaxed);
                return {};
            },
            &sync_pool, &cache);
        prewarmer.wait();
        CHECK(prewarmer.done());
        CHECK(built.load() == 16);
        CHECK(prewarmer.progress().completed == 16U);
        CHECK(prewarmer.progress().failed == 0U);
        CHECK(cache.keys().size() == 16U);
        CHECK(cache.stats().warmed == 16U);
    }

    {
        render::PsoCache cache({});
        render::PsoPrewarmer prewarmer;
        jobs::Pool mt_pool(4);
        std::atomic<int> built{0};
        prewarmer.start(
            keys,
            [&](const render::PipelineKey& k) -> Result<void> {
                if (k.shader == "shader_5") {
                    return make_error(ErrorCode::PlatformFailure, "simulated fail");
                }
                built.fetch_add(1, std::memory_order_relaxed);
                return {};
            },
            &mt_pool, &cache);
        prewarmer.wait();
        CHECK(prewarmer.done());
        CHECK(built.load() == 15);
        CHECK(prewarmer.progress().completed == 15U);
        CHECK(prewarmer.progress().failed == 1U);
        CHECK(cache.keys().size() == 15U);
        CHECK(cache.stats().warmed == 15U);

        prewarmer.start(
            keys,
            [&](const render::PipelineKey&) -> Result<void> {
                prewarmer.cancel();
                return {};
            },
            &mt_pool, &cache);
        prewarmer.wait();
        CHECK(prewarmer.done());
        CHECK(prewarmer.progress().cancelled);
    }
}
