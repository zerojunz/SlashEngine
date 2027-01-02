#pragma once

#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <new>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace slash::core {

enum class MemoryTag : std::uint8_t {
    Core = 0,
    Asset,
    World,
    Scene3D,
    Render,
    Physics,
    Audio,
    Ui,
    Script,
    Temp,
    Count,
};

[[nodiscard]] std::string_view memory_tag_name(MemoryTag tag) noexcept;

struct MemoryTagStats {
    std::size_t current_bytes = 0;
    std::size_t peak_bytes = 0;
    std::uint64_t allocations = 0;
    std::uint64_t frees = 0;
    std::size_t budget_bytes = 0;
};

void record_allocation(MemoryTag tag, std::size_t bytes) noexcept;
void record_deallocation(MemoryTag tag, std::size_t bytes) noexcept;
void set_memory_budget(MemoryTag tag, std::size_t budget_bytes) noexcept;
[[nodiscard]] MemoryTagStats memory_stats(MemoryTag tag) noexcept;
[[nodiscard]] bool memory_over_budget(MemoryTag tag) noexcept;

class LinearAllocator {
public:
    explicit LinearAllocator(std::size_t capacity_bytes, MemoryTag tag = MemoryTag::Temp);
    ~LinearAllocator();

    LinearAllocator(const LinearAllocator&) = delete;
    LinearAllocator& operator=(const LinearAllocator&) = delete;
    LinearAllocator(LinearAllocator&& other) noexcept;
    LinearAllocator& operator=(LinearAllocator&& other) noexcept;

    [[nodiscard]] void* allocate(std::size_t size_bytes,
                                 std::size_t alignment = alignof(std::max_align_t)) noexcept;

    template <typename T, typename... Args>
    [[nodiscard]] T* create(Args&&... args) {
        static_assert(std::is_trivially_destructible_v<T>,
                      "LinearAllocator::create requires trivially destructible types");
        void* mem = allocate(sizeof(T), alignof(T));
        if (mem == nullptr) {
            return nullptr;
        }
        return ::new (mem) T(std::forward<Args>(args)...);
    }

    void reset() noexcept;

    [[nodiscard]] std::size_t used() const noexcept { return offset_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::size_t remaining() const noexcept { return capacity_ - offset_; }
    [[nodiscard]] std::size_t high_water_mark() const noexcept { return high_water_; }
    [[nodiscard]] MemoryTag tag() const noexcept { return tag_; }

private:
    std::byte* buffer_ = nullptr;
    std::size_t capacity_ = 0;
    std::size_t offset_ = 0;
    std::size_t high_water_ = 0;
    MemoryTag tag_ = MemoryTag::Temp;
};

class PoolAllocator {
public:
    PoolAllocator(std::size_t block_size, std::size_t blocks_per_chunk,
                  std::size_t alignment = alignof(std::max_align_t),
                  MemoryTag tag = MemoryTag::Core);
    ~PoolAllocator();

    PoolAllocator(const PoolAllocator&) = delete;
    PoolAllocator& operator=(const PoolAllocator&) = delete;
    PoolAllocator(PoolAllocator&& other) noexcept;
    PoolAllocator& operator=(PoolAllocator&& other) noexcept;

    [[nodiscard]] void* allocate();
    void deallocate(void* ptr) noexcept;
    void reset() noexcept;

    [[nodiscard]] std::size_t block_size() const noexcept { return block_size_; }
    [[nodiscard]] std::size_t allocated_blocks() const noexcept { return allocated_; }
    [[nodiscard]] std::size_t capacity_blocks() const noexcept {
        return chunks_.size() * blocks_per_chunk_;
    }
    [[nodiscard]] std::size_t chunk_count() const noexcept { return chunks_.size(); }
    [[nodiscard]] MemoryTag tag() const noexcept { return tag_; }

private:
    struct FreeNode {
        FreeNode* next = nullptr;
    };

    bool grow();
    void release_all() noexcept;

    std::size_t block_size_ = 0;
    std::size_t blocks_per_chunk_ = 0;
    std::size_t alignment_ = alignof(std::max_align_t);
    MemoryTag tag_ = MemoryTag::Core;
    std::vector<std::byte*> chunks_;
    FreeNode* free_head_ = nullptr;
    std::size_t allocated_ = 0;
};

class VirtualArena {
public:
    VirtualArena() = default;
    ~VirtualArena();

    VirtualArena(const VirtualArena&) = delete;
    VirtualArena& operator=(const VirtualArena&) = delete;
    VirtualArena(VirtualArena&& other) noexcept;
    VirtualArena& operator=(VirtualArena&& other) noexcept;

    [[nodiscard]] static Result<VirtualArena> reserve(std::size_t reserve_bytes,
                                                      MemoryTag tag = MemoryTag::Core);

    [[nodiscard]] void* allocate(std::size_t size_bytes,
                                 std::size_t alignment = alignof(std::max_align_t));
    void reset(bool decommit = false);

    [[nodiscard]] bool valid() const noexcept { return base_ != nullptr; }
    [[nodiscard]] std::size_t reserved() const noexcept { return reserved_; }
    [[nodiscard]] std::size_t committed() const noexcept { return committed_; }
    [[nodiscard]] std::size_t used() const noexcept { return offset_; }
    [[nodiscard]] std::size_t high_water_mark() const noexcept { return high_water_; }
    [[nodiscard]] std::size_t page_size() const noexcept { return page_size_; }
    [[nodiscard]] MemoryTag tag() const noexcept { return tag_; }

private:
    void release() noexcept;
    bool commit_up_to(std::size_t needed_bytes);

    std::byte* base_ = nullptr;
    std::size_t reserved_ = 0;
    std::size_t committed_ = 0;
    std::size_t offset_ = 0;
    std::size_t high_water_ = 0;
    std::size_t page_size_ = 4096;
    MemoryTag tag_ = MemoryTag::Core;
    bool os_backed_ = false;
};

}
