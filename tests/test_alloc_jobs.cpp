#include "slash/core/alloc.hpp"
#include "slash/core/jobs.hpp"

#include <doctest/doctest.h>

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>

namespace core = slash::core;
namespace jobs = slash::jobs;

TEST_SUITE("alloc_jobs") {

    TEST_CASE(
        "LinearAllocator alignment, tight 1-byte packing, overflow rejection and move semantics") {
        const auto before = core::memory_stats(core::MemoryTag::Temp);
        {
            core::LinearAllocator arena(1024, core::MemoryTag::Temp);
            CHECK(arena.capacity() == 1024U);
            CHECK(arena.used() == 0U);
            CHECK(arena.high_water_mark() == 0U);
            CHECK(core::memory_stats(core::MemoryTag::Temp).current_bytes >=
                  before.current_bytes + 1024U);

            void* b1 = arena.allocate(1, 1);
            void* b2 = arena.allocate(1, 1);
            REQUIRE(b1 != nullptr);
            REQUIRE(b2 != nullptr);
            CHECK(static_cast<std::byte*>(b2) - static_cast<std::byte*>(b1) == 1);

            void* p1 = arena.allocate(13, 8);
            REQUIRE(p1 != nullptr);
            CHECK((reinterpret_cast<std::uintptr_t>(p1) % 8U) == 0U);

            void* p2 = arena.allocate(64, 64);
            REQUIRE(p2 != nullptr);
            CHECK((reinterpret_cast<std::uintptr_t>(p2) % 64U) == 0U);

            CHECK(arena.allocate(16, (std::numeric_limits<std::size_t>::max() / 2U) + 2U) ==
                  nullptr);
            CHECK(arena.allocate(std::numeric_limits<std::size_t>::max(), 16) == nullptr);

            struct alignas(32) Pair {
                std::uint64_t a;
                std::uint64_t b;
                std::uint64_t pad0 = 0U;
                std::uint64_t pad1 = 0U;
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

            core::LinearAllocator moved(std::move(arena));
            CHECK(arena.capacity() == 0U);
            CHECK(moved.capacity() == 1024U);

            core::LinearAllocator target(256, core::MemoryTag::Temp);
            target = std::move(moved);
            CHECK(moved.capacity() == 0U);
            CHECK(target.capacity() == 1024U);
        }
        const core::LinearAllocator huge(std::numeric_limits<std::size_t>::max(),
                                         core::MemoryTag::Temp);
        CHECK(huge.capacity() == 0U);
        CHECK(core::memory_stats(core::MemoryTag::Temp).current_bytes == before.current_bytes);
    }

    TEST_CASE(
        "PoolAllocator slab growth, small blocks, overflow guard, telemetry and move semantics") {
        const auto before = core::memory_stats(core::MemoryTag::World);
        {
            core::PoolAllocator tiny(1, 4, 8, core::MemoryTag::World);
            CHECK(tiny.block_size() >= sizeof(void*));
            void* tp = tiny.allocate();
            REQUIRE(tp != nullptr);
            tiny.deallocate(tp);
            CHECK(tiny.allocated_blocks() == 0U);

            core::PoolAllocator overflow_pool(std::numeric_limits<std::size_t>::max() / 2U, 4, 16,
                                              core::MemoryTag::World);
            CHECK(overflow_pool.block_size() == 0U);
            CHECK(overflow_pool.allocate() == nullptr);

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
            CHECK(core::memory_stats(core::MemoryTag::World).current_bytes > before.current_bytes);

            void* recycled = ptrs.back();
            pool.deallocate(recycled);
            ptrs.pop_back();
            CHECK(pool.allocated_blocks() == 9U);
            CHECK(pool.allocate() == recycled);
            CHECK(pool.allocated_blocks() == 10U);

            pool.reset();
            CHECK(pool.allocated_blocks() == 0U);
            CHECK(pool.chunk_count() == 3U);

            core::PoolAllocator moved(std::move(pool));
            CHECK(pool.chunk_count() == 0U);
            CHECK(moved.chunk_count() == 3U);

            core::PoolAllocator target(64, 2, 16, core::MemoryTag::World);
            REQUIRE(target.allocate() != nullptr);
            target = std::move(moved);
            CHECK(moved.chunk_count() == 0U);
            CHECK(target.chunk_count() == 3U);
        }
        CHECK(core::memory_stats(core::MemoryTag::World).current_bytes == before.current_bytes);
    }

    TEST_CASE("VirtualArena reserve, super-page alignment, decommit, overflow and move semantics") {
        const auto before = core::memory_stats(core::MemoryTag::Scene3D);
        CHECK_FALSE(core::VirtualArena::reserve(0, core::MemoryTag::Scene3D).ok());
        CHECK_FALSE(core::VirtualArena::reserve(std::numeric_limits<std::size_t>::max(),
                                                core::MemoryTag::Scene3D)
                        .ok());

        {
            auto arena_res =
                core::VirtualArena::reserve(4U * 1024U * 1024U, core::MemoryTag::Scene3D);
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

            const std::size_t big_align = std::max<std::size_t>(arena.page_size() * 4U, 65536U);
            void* aligned_super = arena.allocate(256, big_align);
            REQUIRE(aligned_super != nullptr);
            CHECK((reinterpret_cast<std::uintptr_t>(aligned_super) % big_align) == 0U);
            std::memset(aligned_super, 0x42, 256);

            CHECK(arena.allocate(16, (std::numeric_limits<std::size_t>::max() / 2U) + 2U) ==
                  nullptr);
            CHECK(arena.allocate(arena.reserved() + 1U, 16) == nullptr);

            const std::size_t committed_before_soft_reset = arena.committed();
            arena.reset(false);
            CHECK(arena.used() == 0U);
            CHECK(arena.committed() == committed_before_soft_reset);

            arena.reset(true);
            CHECK(arena.used() == 0U);
            CHECK(arena.committed() == 0U);
            CHECK(core::memory_stats(core::MemoryTag::Scene3D).current_bytes ==
                  before.current_bytes);

            void* c = arena.allocate(64, 16);
            REQUIRE(c != nullptr);
            std::memset(c, 0x7E, 64);
            CHECK(arena.committed() >= arena.page_size());

            auto arena2_res = core::VirtualArena::reserve(65536U, core::MemoryTag::Scene3D);
            REQUIRE(arena2_res.ok());
            core::VirtualArena arena2 = std::move(arena2_res).value();
            REQUIRE(arena2.allocate(64, 16) != nullptr);
            arena2 = std::move(arena);
            CHECK_FALSE(arena.valid());
            CHECK(arena2.valid());
        }
        CHECK(core::memory_stats(core::MemoryTag::Scene3D).current_bytes == before.current_bytes);
    }

    TEST_CASE("MemoryTag budgets and multi-threaded counter contention") {
        core::set_memory_budget(core::MemoryTag::Script, 512U);
        CHECK_FALSE(core::memory_over_budget(core::MemoryTag::Script));
        {
            core::LinearAllocator over(1024U, core::MemoryTag::Script);
            CHECK(core::memory_over_budget(core::MemoryTag::Script));
        }
        CHECK_FALSE(core::memory_over_budget(core::MemoryTag::Script));
        core::set_memory_budget(core::MemoryTag::Script, 0U);

        const auto before = core::memory_stats(core::MemoryTag::Render);
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([] {
                for (int i = 0; i < 64; ++i) {
                    core::record_allocation(core::MemoryTag::Render, 128U);
                    core::record_deallocation(core::MemoryTag::Render, 128U);
                }
            });
        }
        for (std::thread& th : threads) {
            th.join();
        }
        const auto after = core::memory_stats(core::MemoryTag::Render);
        CHECK(after.current_bytes == before.current_bytes);
        CHECK(after.allocations >= before.allocations + 256U);
        CHECK(after.frees >= before.frees + 256U);
        CHECK(after.peak_bytes >= before.peak_bytes);
    }

    TEST_CASE(
        "Job DAG dependencies, duplicate/completed deps, deep Pool(0) chain and High priority") {
        for (const int threads : {0, 1, 4}) {
            CAPTURE(threads);
            jobs::Pool pool(threads);
            std::atomic<int> a_val{0};
            std::atomic<int> b_val{0};
            std::atomic<int> c_val{0};
            std::atomic<int> d_val{0};

            const jobs::JobHandle a =
                pool.add_job([&] { a_val.store(10, std::memory_order_release); });
            const std::array<jobs::JobHandle, 3> dup_and_invalid{a, jobs::JobHandle{}, a};
            const jobs::JobHandle b = pool.after(dup_and_invalid, [&] {
                b_val.store(a_val.load(std::memory_order_acquire) + 5, std::memory_order_release);
            });
            const std::array<jobs::JobHandle, 1> dep_a{a};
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

            std::atomic<int> after_done{0};
            const std::array<jobs::JobHandle, 1> done_dep{d};
            const jobs::JobHandle e = pool.after(done_dep, [&] { after_done.store(99); });
            e.wait();
            CHECK(after_done.load() == 99);
        }

        {
            jobs::Pool serial(0);
            int counter = 0;
            jobs::JobHandle cur = serial.add_job([&] { ++counter; });
            for (int i = 0; i < 2000; ++i) {
                const std::array<jobs::JobHandle, 1> dep{cur};
                cur = serial.after(dep, [&] { ++counter; });
            }
            cur.wait();
            CHECK(counter == 2001);
        }

        {
            jobs::Pool single(1);
            std::mutex m;
            std::condition_variable cv;
            bool in_blocker = false;
            bool release = false;
            std::vector<int> order;

            const jobs::JobHandle blocker = single.add_job([&] {
                {
                    const std::scoped_lock lk(m);
                    in_blocker = true;
                }
                cv.notify_all();
                std::unique_lock lk(m);
                cv.wait(lk, [&] { return release; });
            });
            {
                std::unique_lock lk(m);
                cv.wait(lk, [&] { return in_blocker; });
            }
            const jobs::JobHandle low = single.add_job(
                [&] {
                    const std::scoped_lock lk(m);
                    order.push_back(1);
                },
                {}, jobs::JobPriority::Low);
            const jobs::JobHandle high = single.add_job(
                [&] {
                    const std::scoped_lock lk(m);
                    order.push_back(3);
                },
                {}, jobs::JobPriority::High);
            {
                const std::scoped_lock lk(m);
                release = true;
            }
            cv.notify_all();
            blocker.wait();
            high.wait();
            low.wait();
            REQUIRE(order.size() == 2U);
            CHECK(order[0] == 3);
            CHECK(order[1] == 1);
        }
    }

    TEST_CASE("Work stealing nested fan-out and inline-claimed task drain") {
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

        {
            jobs::Pool pool(2);
            std::atomic<int> count{0};
            std::vector<jobs::TaskId> tids;
            for (int i = 0; i < 16; ++i) {
                tids.push_back(pool.add_task([&] { count.fetch_add(1); }));
            }
            for (auto it = tids.rbegin(); it != tids.rend(); ++it) {
                pool.wait_for_task_completion(*it);
            }
            CHECK(count.load() == 16);
        }
    }
}
