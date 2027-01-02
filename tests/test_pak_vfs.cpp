#include "slash/asset/assets.hpp"
#include "slash/asset/guid.hpp"
#include "slash/asset/pak.hpp"
#include "slash/asset/vfs.hpp"
#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/platform/file.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

std::atomic<std::uint64_t> g_temp_counter{0};

struct TempDir {
    std::filesystem::path dir;

    explicit TempDir(std::string_view tag) {
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto seq = g_temp_counter.fetch_add(1, std::memory_order_relaxed);
        dir = std::filesystem::temp_directory_path() /
              ("slash_pak_vfs_" + std::string(tag) + "_" + std::to_string(now) + "_" +
               std::to_string(seq));
        std::filesystem::create_directories(dir);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void put_u32(std::string& buf, std::size_t off, std::uint32_t v) {
    buf[off + 0] = static_cast<char>(v & 0xFFU);
    buf[off + 1] = static_cast<char>((v >> 8) & 0xFFU);
    buf[off + 2] = static_cast<char>((v >> 16) & 0xFFU);
    buf[off + 3] = static_cast<char>((v >> 24) & 0xFFU);
}

void put_u64(std::string& buf, std::size_t off, std::uint64_t v) {
    for (std::size_t i = 0; i < 8; ++i) {
        buf[off + i] = static_cast<char>((v >> (8U * i)) & 0xFFU);
    }
}

void put_sha256(std::string& buf, std::size_t off, std::string_view data) {
    const std::string hex = slash::sha256_hex(data);
    const auto nib = [](char c) -> std::uint8_t {
        return static_cast<std::uint8_t>(c >= '0' && c <= '9' ? c - '0' : 10 + (c - 'a'));
    };
    for (std::size_t i = 0; i < 32; ++i) {
        buf[off + i] = static_cast<char>((nib(hex[2 * i]) << 4) | nib(hex[(2 * i) + 1]));
    }
}

std::string make_raw_pak(std::uint32_t entry_count, const std::string& payload,
                         const std::string& toc_raw) {
    std::string out(72, '\0');
    out[0] = 'S';
    out[1] = 'L';
    out[2] = 'P';
    out[3] = 'K';
    put_u32(out, 4, 1);
    put_u32(out, 8, 0);
    put_u32(out, 12, entry_count);
    put_u64(out, 16, 72U + payload.size());
    put_u64(out, 24, toc_raw.size());
    put_u64(out, 32, toc_raw.size());
    put_sha256(out, 40, toc_raw);
    out.append(payload);
    out.append(toc_raw);
    return out;
}

std::string make_toc_entry(const slash::asset::Guid& guid, std::string_view path,
                           std::uint64_t data_offset, std::uint64_t raw_size,
                           std::uint64_t stored_size, std::uint8_t codec,
                           std::string_view raw_data) {
    std::string e;
    e.append(reinterpret_cast<const char*>(guid.bytes.data()), guid.bytes.size());
    const std::size_t p_off = e.size();
    e.resize(p_off + 4, '\0');
    put_u32(e, p_off, static_cast<std::uint32_t>(path.size()));
    e.append(path);
    const std::size_t meta_off = e.size();
    e.resize(meta_off + 60, '\0');
    put_u64(e, meta_off + 0, data_offset);
    put_u64(e, meta_off + 8, raw_size);
    put_u64(e, meta_off + 16, stored_size);
    e[meta_off + 24] = static_cast<char>(codec);
    put_sha256(e, meta_off + 28, raw_data);
    return e;
}

}

TEST_SUITE("pak_vfs") {

    TEST_CASE("Guid deterministic derivation, parsing and GuidRegistry round-trip") {
        const slash::asset::Guid g1 = slash::asset::Guid::from_path("scenes/level1.scene.json");
        const slash::asset::Guid g2 = slash::asset::Guid::from_path("scenes/level1.scene.json");
        const slash::asset::Guid g3 = slash::asset::Guid::from_path("scenes/level2.scene.json");

        CHECK_FALSE(g1.is_zero());
        CHECK(g1 == g2);
        CHECK(g1 != g3);
        CHECK((g1.bytes[6] & 0xF0U) == 0x50U);
        CHECK((g1.bytes[8] & 0xC0U) == 0x80U);

        const std::string text = g1.to_string();
        CHECK(text.size() == 36U);
        const auto parsed = slash::asset::Guid::parse(text);
        REQUIRE(parsed.ok());
        CHECK(parsed.value() == g1);

        CHECK_FALSE(slash::asset::Guid::parse("not-a-guid").ok());
        CHECK_FALSE(slash::asset::Guid::parse("zzzzzzzz-zzzz-zzzz-zzzz-zzzzzzzzzzzz").ok());

        slash::asset::GuidRegistry reg;
        const auto r1 = reg.register_path("scenes/level1.scene.json");
        REQUIRE(r1.ok());
        CHECK(r1.value() == g1);
        CHECK(reg.path_of(g1).value() == "scenes/level1.scene.json");
        CHECK(reg.guid_of("scenes/level1.scene.json").value() == g1);

        const auto conflict = reg.register_mapping(g1, "scenes/other.scene.json");
        CHECK_FALSE(conflict.ok());
        CHECK(conflict.error().code == slash::ErrorCode::Conflict);

        const auto r2 = reg.register_path("textures/hero.png");
        REQUIRE(r2.ok());
        CHECK(reg.size() == 2U);

        const slash::json::Value serialized = reg.to_json();
        const auto restored = slash::asset::GuidRegistry::from_json(serialized);
        REQUIRE(restored.ok());
        CHECK(restored.value().size() == 2U);
        CHECK(restored.value().path_of(g1).value() == "scenes/level1.scene.json");
        CHECK(restored.value().guid_of("textures/hero.png").value() == r2.value());

        CHECK(reg.unregister_path("textures/hero.png"));
        CHECK_FALSE(reg.guid_of("textures/hero.png").has_value());
        CHECK(reg.unregister_guid(g1));
        CHECK(reg.empty());
    }

    TEST_CASE("PakWriter and PakReader compression, streaming, integrity and signing") {
        TempDir tmp("pak_rw");
        const std::string compressible(16384, 'A');
        const std::string raw_text = "hello slash pak";
        const std::string json_text = R"({"score":42,"name":"hero"})";

        slash::asset::PakWriter writer;
        REQUIRE(writer.add_bytes("data/big.txt", compressible).ok());
        REQUIRE(writer
                    .add_bytes(
                        "data/raw.txt", raw_text,
                        {.compression = slash::asset::PakCompression::None, .guid = std::nullopt})
                    .ok());
        REQUIRE(writer.add_bytes("config/game.json", json_text).ok());
        CHECK(writer.entry_count() == 3U);

        const auto dup_guid =
            writer.add_bytes("data/collision.txt", "dup",
                             {.compression = slash::asset::PakCompression::Zstd,
                              .guid = slash::asset::Guid::from_path("config/game.json")});
        CHECK_FALSE(dup_guid.ok());
        CHECK(dup_guid.error().code == slash::ErrorCode::Conflict);

        const std::string pak_path = (tmp.dir / "base.pak").string();
        REQUIRE(writer.write_to_file(pak_path, "secret-signing-key").ok());

        const auto reader_res =
            slash::asset::PakReader::open_file(pak_path, {.verify_hashes = true,
                                                          .signing_key = "secret-signing-key",
                                                          .require_signature = true});
        REQUIRE(reader_res.ok());
        const auto reader = reader_res.value();
        CHECK(reader->is_signed());
        CHECK(reader->entries().size() == 3U);

        const auto big_meta = reader->find("data/big.txt");
        REQUIRE(big_meta.has_value());
        CHECK(big_meta->compression == slash::asset::PakCompression::Zstd);
        CHECK(big_meta->stored_size < big_meta->raw_size);

        const auto raw_meta = reader->find("data/raw.txt");
        REQUIRE(raw_meta.has_value());
        CHECK(raw_meta->compression == slash::asset::PakCompression::None);
        CHECK(raw_meta->stored_size == raw_text.size());

        CHECK(reader->read("data/big.txt").value() == compressible);
        CHECK(reader->read("data/raw.txt").value() == raw_text);
        CHECK(reader->read_by_guid(slash::asset::Guid::from_path("config/game.json")).value() ==
              json_text);

        auto zstd_stream = reader->open_stream("data/big.txt");
        REQUIRE(zstd_stream.ok());
        CHECK(zstd_stream.value()->size() == static_cast<std::int64_t>(compressible.size()));
        std::string zstd_buf(compressible.size(), '\0');
        CHECK(zstd_stream.value()->read(std::span<std::byte>(
                  reinterpret_cast<std::byte*>(zstd_buf.data()), zstd_buf.size())) ==
              compressible.size());
        CHECK(zstd_buf == compressible);

        const auto wrong_key = slash::asset::PakReader::open_file(
            pak_path,
            {.verify_hashes = true, .signing_key = "wrong-key", .require_signature = true});
        CHECK_FALSE(wrong_key.ok());
        CHECK(wrong_key.error().code == slash::ErrorCode::PermissionDenied);

        const auto raw_stream_reader =
            slash::asset::PakReader::open_file(pak_path, {.verify_hashes = false,
                                                          .signing_key = "secret-signing-key",
                                                          .require_signature = true});
        REQUIRE(raw_stream_reader.ok());
        auto stream = raw_stream_reader.value()->open_stream("data/raw.txt");
        REQUIRE(stream.ok());
        CHECK(stream.value()->size() == static_cast<std::int64_t>(raw_text.size()));
        CHECK(stream.value()->seek(6, slash::platform::ReadStream::SeekOrigin::Start));
        std::string tail(9, '\0');
        const std::size_t got = stream.value()->read(
            std::span<std::byte>(reinterpret_cast<std::byte*>(tail.data()), tail.size()));
        CHECK(got == 9U);
        CHECK(tail == "slash pak");

        auto pak_bytes = slash::platform::read_file(pak_path);
        REQUIRE(pak_bytes.ok());
        std::string tampered_payload = pak_bytes.value();
        const std::size_t raw_off = static_cast<std::size_t>(raw_meta->data_offset);
        tampered_payload[raw_off] = static_cast<char>(tampered_payload[raw_off] ^ 0xFF);
        const auto tampered_reader = slash::asset::PakReader::open_bytes(
            tampered_payload,
            {.verify_hashes = true, .signing_key = {}, .require_signature = false});
        REQUIRE(tampered_reader.ok());
        CHECK_FALSE(tampered_reader.value()->read("data/raw.txt").ok());
        CHECK_FALSE(tampered_reader.value()->open_stream("data/raw.txt").ok());

        std::string tampered_toc = pak_bytes.value();
        tampered_toc[tampered_toc.size() - 40U] =
            static_cast<char>(tampered_toc[tampered_toc.size() - 40U] ^ 0x55);
        CHECK_FALSE(slash::asset::PakReader::open_bytes(tampered_toc).ok());

        std::vector<std::thread> workers;
        std::atomic<int> failures{0};
        for (int t = 0; t < 8; ++t) {
            workers.emplace_back([&]() {
                for (int i = 0; i < 16; ++i) {
                    auto a = reader->read("data/big.txt");
                    auto b = reader->read("data/raw.txt");
                    if (!a.ok() || a.value() != compressible || !b.ok() || b.value() != raw_text) {
                        failures.fetch_add(1);
                    }
                }
            });
        }
        for (std::thread& th : workers) {
            th.join();
        }
        CHECK(failures.load() == 0);
    }

    TEST_CASE("PakReader rejects malformed, untrusted and unsigned archives") {
        const std::string huge_count = make_raw_pak(0xFFFFFFFFU, "", "");
        CHECK_FALSE(slash::asset::PakReader::open_bytes(huge_count).ok());

        std::string overflow_toc(20 + 60, '\0');
        put_u32(overflow_toc, 16, 0xFFFFFFF0U);
        const std::string path_overflow = make_raw_pak(1, "", overflow_toc);
        CHECK_FALSE(slash::asset::PakReader::open_bytes(path_overflow).ok());

        const slash::asset::Guid g_a = slash::asset::Guid::from_path("a.txt");
        const std::string bad_codec =
            make_raw_pak(1, "hi", make_toc_entry(g_a, "a.txt", 72, 2, 2, 99, "hi"));
        CHECK_FALSE(slash::asset::PakReader::open_bytes(bad_codec).ok());

        const std::string oob_offset =
            make_raw_pak(1, "hi", make_toc_entry(g_a, "a.txt", 9999, 2, 2, 0, "hi"));
        CHECK_FALSE(slash::asset::PakReader::open_bytes(oob_offset).ok());

        const std::string traversal =
            make_raw_pak(1, "hi", make_toc_entry(g_a, "../evil.txt", 72, 2, 2, 0, "hi"));
        CHECK_FALSE(slash::asset::PakReader::open_bytes(traversal).ok());

        const std::string dup_path = make_raw_pak(
            2, "hi",
            make_toc_entry(g_a, "a.txt", 72, 2, 2, 0, "hi") +
                make_toc_entry(slash::asset::Guid::from_path("b.txt"), "a.txt", 72, 2, 2, 0, "hi"));
        CHECK_FALSE(slash::asset::PakReader::open_bytes(dup_path).ok());

        const std::string dup_guid =
            make_raw_pak(2, "hi",
                         make_toc_entry(g_a, "a.txt", 72, 2, 2, 0, "hi") +
                             make_toc_entry(g_a, "b.txt", 72, 2, 2, 0, "hi"));
        CHECK_FALSE(slash::asset::PakReader::open_bytes(dup_guid).ok());

        slash::asset::PakWriter unsigned_writer;
        REQUIRE(unsigned_writer.add_bytes("a.txt", "hello").ok());
        const std::string unsigned_bytes = unsigned_writer.finish_to_bytes().value();

        const auto unsigned_with_key = slash::asset::PakReader::open_bytes(
            unsigned_bytes,
            {.verify_hashes = true, .signing_key = "key", .require_signature = false});
        CHECK_FALSE(unsigned_with_key.ok());
        CHECK(unsigned_with_key.error().code == slash::ErrorCode::PermissionDenied);

        const auto unsigned_req = slash::asset::PakReader::open_bytes(
            unsigned_bytes, {.verify_hashes = true, .signing_key = {}, .require_signature = true});
        CHECK_FALSE(unsigned_req.ok());
        CHECK(unsigned_req.error().code == slash::ErrorCode::PermissionDenied);

        std::string trailing = unsigned_bytes + "EXTRA";
        CHECK_FALSE(slash::asset::PakReader::open_bytes(trailing).ok());
    }

    TEST_CASE("Vfs priority layering, prefix mounts, error propagation and 45+ base paks") {
        TempDir tmp("vfs_layers");
        const auto data_dir = tmp.dir / "data";
        const auto patches_dir = data_dir / "patches";
        std::filesystem::create_directories(data_dir / "config");
        std::filesystem::create_directories(patches_dir);

        for (int i = 0; i < 45; ++i) {
            slash::asset::PakWriter base_pak;
            const std::string idx = (i < 10 ? "0" : "") + std::to_string(i);
            REQUIRE(base_pak.add_bytes("config/a.txt", "base-" + idx).ok());
            REQUIRE(base_pak.add_bytes("config/b.txt", "base-b-" + idx).ok());
            REQUIRE(base_pak.add_bytes("config/c.txt", "base-c-" + idx).ok());
            REQUIRE(base_pak.write_to_file((data_dir / ("base_" + idx + ".pak")).string()).ok());
        }
        REQUIRE(
            slash::platform::write_file((data_dir / "zz_corrupt.pak").string(), "not-a-pak").ok());

        REQUIRE(
            slash::platform::write_file((data_dir / "config" / "b.txt").string(), "loose-b").ok());
        REQUIRE(
            slash::platform::write_file((data_dir / "config" / "c.txt").string(), "loose-c").ok());

        slash::asset::PakWriter patch_pak;
        REQUIRE(patch_pak.add_bytes("config/c.txt", "patch-c").ok());
        REQUIRE(patch_pak.add_bytes("config/d.txt", "patch-d").ok());
        REQUIRE(patch_pak.write_to_file((patches_dir / "01_hotfix.pak").string()).ok());

        const slash::asset::FileSource mounted =
            slash::asset::Vfs::mount_data_directory(data_dir.string());
        slash::asset::Assets assets(mounted);

        CHECK(*assets.load<std::string>("config/a.txt").value() == "base-44");
        CHECK(*assets.load<std::string>("config/b.txt").value() == "loose-b");
        CHECK(*assets.load<std::string>("config/c.txt").value() == "patch-c");
        CHECK(*assets.load<std::string>("config/d.txt").value() == "patch-d");

        slash::asset::PakWriter dlc_pak;
        REQUIRE(dlc_pak.add_bytes("map.txt", "dlc-map").ok());
        const auto dlc_reader =
            slash::asset::PakReader::open_bytes(dlc_pak.finish_to_bytes().value()).value();

        slash::asset::Vfs vfs;
        vfs.mount_pak(dlc_reader, 10, "dlc", "dlc/");
        CHECK(vfs.exists("dlc/map.txt"));
        CHECK(vfs.read("dlc/map.txt").value() == "dlc-map");
        CHECK_FALSE(vfs.exists("dlc_extra/map.txt"));
        CHECK_FALSE(vfs.exists("map.txt"));
        CHECK(vfs.unmount("dlc"));
        CHECK_FALSE(vfs.exists("dlc/map.txt"));

        slash::asset::Vfs err_vfs;
        err_vfs.mount(
            slash::asset::FileSource{
                .read = [](std::string_view /*p*/) -> slash::Result<std::string> {
                    return slash::make_error(slash::ErrorCode::PermissionDenied, "denied");
                },
                .stamp = [](std::string_view /*p*/) -> std::optional<slash::asset::FileStamp> {
                    return slash::asset::FileStamp{.modified = 1, .size = 1};
                },
            },
            10, "restricted");
        err_vfs.mount(
            slash::asset::FileSource{
                .read = [](std::string_view /*p*/) -> slash::Result<std::string> {
                    return std::string("fallback");
                },
                .stamp = [](std::string_view /*p*/) -> std::optional<slash::asset::FileStamp> {
                    return slash::asset::FileStamp{.modified = 1, .size = 8};
                },
            },
            1, "fallback");
        const auto denied = err_vfs.read("secret.txt");
        CHECK_FALSE(denied.ok());
        CHECK(denied.error().code == slash::ErrorCode::PermissionDenied);
    }

    TEST_CASE(
        "Assets async loading, deduplication, poll lock-freedom, priority, budget and shutdown") {
        TempDir tmp("assets_async");
        for (int i = 0; i < 16; ++i) {
            const std::string payload(256, static_cast<char>('a' + (i % 26)));
            REQUIRE(slash::platform::write_file(
                        (tmp.dir / ("item_" + std::to_string(i) + ".txt")).string(), payload)
                        .ok());
        }

        slash::asset::Assets assets(slash::asset::folder_source(tmp.dir.string()));

        auto sync_h = assets.load_async<std::string>("item_0.txt");
        CHECK(sync_h.ready());
        const auto sync_res = sync_h.get();
        REQUIRE(sync_res.ok());
        CHECK(sync_res.value()->size() == 256U);

        slash::jobs::Pool zero_pool(0);
        assets.set_job_pool(&zero_pool);
        auto zero_h = assets.load_async<std::string>("item_1.txt");
        CHECK(zero_h.ready());
        REQUIRE(zero_h.get().ok());

        slash::jobs::Pool pool(4);
        assets.set_job_pool(&pool);
        std::vector<slash::asset::AsyncHandle<std::string>> handles;
        handles.reserve(16);
        for (int i = 0; i < 16; ++i) {
            handles.push_back(assets.load_async<std::string>(
                "item_" + std::to_string(i) + ".txt",
                i % 2 == 0 ? slash::asset::LoadPriority::High : slash::asset::LoadPriority::Low));
        }
        auto dup =
            assets.load_async<std::string>("item_4.txt", slash::asset::LoadPriority::Critical);
        auto missing = assets.load_async<std::string>("missing.txt");

        std::vector<slash::asset::Handle<std::string>> loaded;
        for (int i = 0; i < 16; ++i) {
            auto r = handles[static_cast<std::size_t>(i)].get();
            REQUIRE(r.ok());
            CHECK(r.value()->size() == 256U);
            loaded.push_back(std::move(r).value());
        }
        const auto dup_res = dup.get();
        REQUIRE(dup_res.ok());
        CHECK(dup_res.value().identity() == loaded[4].identity());
        CHECK_FALSE(missing.get().ok());
        CHECK(missing.failed());

        loaded.clear();
        const std::size_t one_bytes =
            sizeof(std::string) + slash::json::heap_bytes(std::string(256, 'a'));
        assets.set_budget(one_bytes * 3U);

        for (int i = 0; i < 6; ++i) {
            auto r = assets.load<std::string>("item_" + std::to_string(i) + ".txt");
            REQUIRE(r.ok());
        }
        const auto st = assets.stats();
        CHECK(st.budget_bytes == one_bytes * 3U);
        CHECK(st.cached_assets <= 3U);
        CHECK(st.cached_bytes <= st.budget_bytes);
        CHECK(st.evictions >= 3U);

        const std::size_t evicted_all = assets.evict_lru(0);
        CHECK(evicted_all == st.cached_assets);
        CHECK(assets.stats().cached_assets == 0U);
        CHECK(assets.stats().cached_bytes == 0U);

        {
            slash::asset::Assets dedup_assets(slash::asset::folder_source(tmp.dir.string()));
            std::atomic<int> loader_calls{0};
            std::mutex gate_m;
            std::condition_variable gate_cv;
            bool started_first = false;
            bool release_first = false;
            dedup_assets.add_type<int>(
                "dedup", {".txt"},
                [&](std::string_view /*text*/, std::string_view /*path*/) -> slash::Result<int> {
                    const int call = loader_calls.fetch_add(1, std::memory_order_acq_rel);
                    if (call == 0) {
                        {
                            const std::scoped_lock lk(gate_m);
                            started_first = true;
                        }
                        gate_cv.notify_all();
                        std::unique_lock lk(gate_m);
                        gate_cv.wait(lk, [&]() { return release_first; });
                    }
                    return 7;
                });
            dedup_assets.set_job_pool(&pool);

            auto first = dedup_assets.load_async<int>("item_0.txt");
            {
                std::unique_lock lk(gate_m);
                gate_cv.wait(lk, [&]() { return started_first; });
            }
            std::vector<slash::asset::AsyncHandle<int>> coalesced;
            for (int i = 0; i < 6; ++i) {
                coalesced.push_back(dedup_assets.load_async<int>("item_0.txt"));
            }
            {
                const std::scoped_lock lk(gate_m);
                release_first = true;
            }
            gate_cv.notify_all();
            const auto h0 = first.get();
            REQUIRE(h0.ok());
            for (const auto& h : coalesced) {
                const auto hr = h.get();
                REQUIRE(hr.ok());
                CHECK(hr.value().identity() == h0.value().identity());
            }
            CHECK(loader_calls.load() == 1);
        }

        {
            slash::asset::Assets poll_assets(slash::asset::folder_source(tmp.dir.string()));
            poll_assets.set_job_pool(&pool);
            poll_assets.add_type<int>(
                "reentrant_poll", {".txt"},
                [&](std::string_view /*text*/, std::string_view path) -> slash::Result<int> {
                    if (path == "item_0.txt") {
                        auto dep = poll_assets.load_async<std::string>("item_1.txt");
                        auto r = dep.get();
                        if (!r) {
                            return r.error();
                        }
                    }
                    return 9;
                });
            auto held = poll_assets.load<int>("item_0.txt");
            REQUIRE(held.ok());
            poll_assets.mark_changed("item_0.txt");
            const auto changes = poll_assets.poll();
            REQUIRE(changes.size() == 1U);
            CHECK(changes[0].error.empty());
            CHECK(changes[0].version == 2U);
        }

        {
            slash::jobs::Pool single(1);
            std::mutex sync_m;
            std::condition_variable sync_cv;
            bool in_blocker = false;
            bool gate_open = false;
            std::vector<std::string> load_order;

            slash::asset::Assets prio_assets(slash::asset::folder_source(tmp.dir.string()));
            prio_assets.add_type<int>(
                "order", {".txt"},
                [&](std::string_view /*text*/, std::string_view path) -> slash::Result<int> {
                    if (path == "item_0.txt") {
                        {
                            const std::scoped_lock lk(sync_m);
                            in_blocker = true;
                        }
                        sync_cv.notify_all();
                        std::unique_lock lk(sync_m);
                        sync_cv.wait(lk, [&]() { return gate_open; });
                    }
                    {
                        const std::scoped_lock lk(sync_m);
                        load_order.emplace_back(path);
                    }
                    return 1;
                });
            prio_assets.set_job_pool(&single);

            auto blocker =
                prio_assets.load_async<int>("item_0.txt", slash::asset::LoadPriority::Normal);
            {
                std::unique_lock lk(sync_m);
                sync_cv.wait(lk, [&]() { return in_blocker; });
            }
            auto low = prio_assets.load_async<int>("item_1.txt", slash::asset::LoadPriority::Low);
            auto cancelled =
                prio_assets.load_async<int>("item_2.txt", slash::asset::LoadPriority::Low);
            auto critical =
                prio_assets.load_async<int>("item_3.txt", slash::asset::LoadPriority::Critical);
            cancelled.cancel();
            CHECK(cancelled.cancelled());
            CHECK_FALSE(cancelled.get().ok());

            {
                const std::scoped_lock lk(sync_m);
                gate_open = true;
            }
            sync_cv.notify_all();
            REQUIRE(blocker.get().ok());
            REQUIRE(critical.get().ok());
            REQUIRE(low.get().ok());

            REQUIRE(load_order.size() == 3U);
            CHECK(load_order[0] == "item_0.txt");
            CHECK(load_order[1] == "item_3.txt");
            CHECK(load_order[2] == "item_1.txt");
        }

        {
            slash::asset::AsyncHandle<std::string> dangling;
            {
                slash::asset::Assets dying(slash::asset::folder_source(tmp.dir.string()));
                dying.set_job_pool(&pool);
                for (int i = 0; i < 8; ++i) {
                    dangling = dying.load_async<std::string>("item_" + std::to_string(i) + ".txt");
                }
                (void)dying.list();
            }
            dangling.wait();
            CHECK(dangling.ready());
        }
    }
}
