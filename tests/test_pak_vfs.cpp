#include "slash/asset/assets.hpp"
#include "slash/asset/guid.hpp"
#include "slash/asset/pak.hpp"
#include "slash/asset/vfs.hpp"
#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/file.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {

struct TempDir {
    std::filesystem::path dir;

    explicit TempDir(std::string_view tag) {
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        dir = std::filesystem::temp_directory_path() /
              ("slash_pak_vfs_" + std::string(tag) + "_" + std::to_string(now));
        std::filesystem::create_directories(dir);
    }

    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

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
                    .add_bytes("data/raw.txt", raw_text,
                               {.compression = slash::asset::PakCompression::None})
                    .ok());
        REQUIRE(writer.add_bytes("config/game.json", json_text).ok());
        CHECK(writer.entry_count() == 3U);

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
        const auto tampered_reader =
            slash::asset::PakReader::open_bytes(tampered_payload, {.verify_hashes = true});
        REQUIRE(tampered_reader.ok());
        const auto tampered_read = tampered_reader.value()->read("data/raw.txt");
        CHECK_FALSE(tampered_read.ok());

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

    TEST_CASE("Vfs priority layering, prefix mounts and data directory auto-mount") {
        TempDir tmp("vfs_layers");
        const auto data_dir = tmp.dir / "data";
        const auto patches_dir = data_dir / "patches";
        std::filesystem::create_directories(data_dir / "config");
        std::filesystem::create_directories(patches_dir);

        slash::asset::PakWriter base_pak;
        REQUIRE(base_pak.add_bytes("config/a.txt", "base-a").ok());
        REQUIRE(base_pak.add_bytes("config/b.txt", "base-b").ok());
        REQUIRE(base_pak.add_bytes("config/c.txt", "base-c").ok());
        REQUIRE(base_pak.write_to_file((data_dir / "01_base.pak").string()).ok());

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

        CHECK(*assets.load<std::string>("config/a.txt").value() == "base-a");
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
        CHECK_FALSE(vfs.exists("map.txt"));
        CHECK(vfs.unmount("dlc"));
        CHECK_FALSE(vfs.exists("dlc/map.txt"));
    }

    TEST_CASE("Assets async loading, priority, cancellation, budget and LRU eviction") {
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

        slash::jobs::Pool single(1);
        std::atomic<bool> gate{false};
        std::atomic<bool> in_blocker{false};
        std::vector<std::string> load_order;
        std::mutex order_mutex;

        slash::asset::Assets prio_assets(slash::asset::folder_source(tmp.dir.string()));
        prio_assets.add_type<int>(
            "order", {".txt"},
            [&](std::string_view /*text*/, std::string_view path) -> slash::Result<int> {
                if (path == "item_0.txt") {
                    in_blocker.store(true, std::memory_order_release);
                    while (!gate.load(std::memory_order_acquire)) {
                        std::this_thread::yield();
                    }
                }
                {
                    std::scoped_lock lk(order_mutex);
                    load_order.emplace_back(path);
                }
                return 1;
            });
        prio_assets.set_job_pool(&single);

        auto blocker =
            prio_assets.load_async<int>("item_0.txt", slash::asset::LoadPriority::Normal);
        while (!in_blocker.load(std::memory_order_acquire)) {
            std::this_thread::yield();
        }
        auto low = prio_assets.load_async<int>("item_1.txt", slash::asset::LoadPriority::Low);
        auto cancelled = prio_assets.load_async<int>("item_2.txt", slash::asset::LoadPriority::Low);
        auto critical =
            prio_assets.load_async<int>("item_3.txt", slash::asset::LoadPriority::Critical);
        cancelled.cancel();
        CHECK(cancelled.cancelled());
        CHECK_FALSE(cancelled.get().ok());

        gate.store(true, std::memory_order_release);
        REQUIRE(blocker.get().ok());
        REQUIRE(critical.get().ok());
        REQUIRE(low.get().ok());

        REQUIRE(load_order.size() == 3U);
        CHECK(load_order[0] == "item_0.txt");
        CHECK(load_order[1] == "item_3.txt");
        CHECK(load_order[2] == "item_1.txt");
    }
}
