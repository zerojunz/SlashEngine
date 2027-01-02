#include "slash/core/alloc.hpp"
#include "slash/core/jobs.hpp"

#include <doctest/doctest.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

namespace core = slash::core;
namespace jobs = slash::jobs;

TEST_SUITE("alloc_jobs") {

    TEST_CASE("LinearAllocator alignment, high water mark, reset and telemetry") {
        const auto before = core::memory_stats(core::MemoryTag::Temp);
        {
            core::LinearAllocator arena(1024, core::MemoryTag::Temp);
            CHECK(arena.capacity() == 1024U);
            CHECK(arena.used() == 0U);
            CHECK(arena.high_water_mark() == 0U);
            CHECK(core::memory_stats(core::MemoryTag::Temp).current_bytes >=
                  before.current_bytes + 1024U);

            void* p1 = arena.allocate(13, 8);
            REQUIRE(p1 != nullptr);
            CHECK((reinterpret_cast<std::uintptr_t>(p1) % 8U) == 0U);

            void* p2 = arena.allocate(64, 64);
            REQUIRE(p2 != nullptr);
            CHECK((reinterpret_cast<std::uintptr_t>(p2) % 64U) == 0U);

            struct alignas(32) Pair {
                std::uint64_t a;
                std::uint64_t b;
            };
            Pair* pair = arena.create<Pair>(11U, 22U);
            REQUIRE(pair != nullptr);
            CHECK((reinterpret_cast<std::uintptr_t>(pair) % 32U) == 0U);
            CHECK(pair->a == 11U);
            CHECK(pair->b == 22U);

            CHECK(arena.allocate(2048, 16) == nullptr);
            const std::size_t hwm = arena.high_water_mark();
            CHECK(hwm == arena.used());

            arena.reset();
            CHECK(arena.used() == 0U);
            CHECK(arena.high_water_mark() == hwm);
        }
        const auto after = core::memory_stats(core::MemoryTag::Temp);
        CHECK(after.current_bytes == before.current_bytes);
    }

    TEST_CASE("PoolAllocator slab growth, reuse and reset") {
        core::PoolAllocator pool(48, 4, 16, core::MemoryTag::World);
        CHECK(pool.block_size() >= 48U);
        CHECK((pool.block_size() % 16U) == 0U);

        std::vector<void*> ptrs;
        for (int i = 0; i < 10; ++i) {
            void* p = pool.allocate();
            REQUIRE(p != nullptr);
            CHECK((reinterpret_cast<std::uintptr_t>(p) % 16U) == 0U);
            std::memset(p, static_cast<int>(i + 1), 48);
            ptrs.push_back(p);
        }
        CHECK(pool.allocated_blocks() == 10U);
        CHECK(pool.chunk_count() == 3U);
        CHECK(pool.capacity_blocks() == 12U);

        void* recycled = ptrs.back();
        pool.deallocate(recycled);
        ptrs.pop_back();
        CHECK(pool.allocated_blocks() == 9U);
        CHECK(pool.allocate() == recycled);
        CHECK(pool.allocated_blocks() == 10U);

        pool.reset();
        CHECK(pool.allocated_blocks() == 0U);
        CHECK(pool.chunk_count() == 3U);
    }

    TEST_CASE("VirtualArena reserve, incremental commit and decommit reset") {
        const auto before = core::memory_stats(core::MemoryTag::Scene3D);
        auto arena_res = core::VirtualArena::reserve(4U * 1024U * 1024U, core::MemoryTag::Scene3D);
        REQUIRE(arena_res.ok());
        core::VirtualArena arena = std::move(arena_res).value();

        CHECK(arena.valid());
        CHECK(arena.reserved() >= 4U * 1024U * 1024U);
        CHECK(arena.used() == 0U);

        void* a = arena.allocate(128, 64);
        REQUIRE(a != nullptr);
        CHECK((reinterpret_cast<std::uintptr_t>(a) % 64U) == 0U);
        std::memset(a, 0x5A, 128);
        CHECK(arena.committed() >= arena.page_size());

        void* b = arena.allocate(200U * 1024U, 16);
        REQUIRE(b != nullptr);
        std::memset(b, 0x3C, 200U * 1024U);
        CHECK(arena.committed() >= 200U * 1024U);

        arena.reset(true);
        CHECK(arena.used() == 0U);
        CHECK(arena.committed() == 0U);
        CHECK(core::memory_stats(core::MemoryTag::Scene3D).current_bytes == before.current_bytes);

        void* c = arena.allocate(64, 16);
        REQUIRE(c != nullptr);
        std::memset(c, 0x7E, 64);
        CHECK(arena.committed() >= arena.page_size());
    }

    TEST_CASE("MemoryTag budgets detect overuse") {
        core::set_memory_budget(core::MemoryTag::Script, 512U);
        CHECK_FALSE(core::memory_over_budget(core::MemoryTag::Script));
        {
            core::LinearAllocator over(1024U, core::MemoryTag::Script);
            CHECK(core::memory_over_budget(core::MemoryTag::Script));
        }
        CHECK_FALSE(core::memory_over_budget(core::MemoryTag::Script));
        core::set_memory_budget(core::MemoryTag::Script, 0U);
    }

    TEST_CASE("Job DAG dependencies, diamond fan-out and cooperative waiting") {
        for (const int threads : {0, 1, 4}) {
            CAPTURE(threads);
            jobs::Pool pool(threads);
            std::atomic<int> a_val{0};
            std::atomic<int> b_val{0};
            std::atomic<int> c_val{0};
            std::atomic<int> d_val{0};

            const jobs::JobHandle a =
                pool.add_job([&] { a_val.store(10, std::memory_order_release); });
            const std::array<jobs::JobHandle, 1> dep_a{a};
            const jobs::JobHandle b = pool.after(dep_a, [&] {
                b_val.store(a_val.load(std::memory_order_acquire) + 5, std::memory_order_release);
            });
            const jobs::JobHandle c = pool.after(dep_a, [&] {
                c_val.store(a_val.load(std::memory_order_acquire) * 2, std::memory_order_release);
            });
            const std::array<jobs::JobHandle, 2> dep_bc{b, c};
            const jobs::JobHandle d = pool.after(
                dep_bc,
                [&] {
                    d_val.store(b_val.load(std::memory_order_acquire) +
                                    c_val.load(std::memory_order_acquire),
                                std::memory_order_release);
                },
                jobs::JobPriority::High);

            d.wait();
            CHECK(d.done());
            CHECK(a_val.load() == 10);
            CHECK(b_val.load() == 15);
            CHECK(c_val.load() == 20);
            CHECK(d_val.load() == 35);
        }
    }

    TEST_CASE("Work stealing handles nested fan-out without deadlock on 1 or 4 threads") {
        for (const int threads : {1, 4}) {
            CAPTURE(threads);
            jobs::Pool pool(threads);
            std::atomic<int> total{0};
            std::vector<jobs::JobHandle> outer;
            for (int i = 0; i < 16; ++i) {
                outer.push_back(pool.add_job([&pool, &total, i] {
                    std::vector<jobs::JobHandle> inner;
                    for (int j = 0; j < 8; ++j) {
                        inner.push_back(
                            pool.add_job([&total, i, j] { total += (i + 1) * (j + 1); }));
                    }
                    for (const jobs::JobHandle& h : inner) {
                        h.wait();
                    }
                }));
            }
            for (const jobs::JobHandle& h : outer) {
                h.wait();
            }
            CHECK(total.load() == 136 * 36);
        }
    }
}
