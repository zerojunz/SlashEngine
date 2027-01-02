#include "slash/core/alloc.hpp"

#include "slash/core/assert.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdlib>
#include <limits>
#include <optional>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace slash::core {

namespace {

constexpr std::size_t kTagCount = static_cast<std::size_t>(MemoryTag::Count);
constexpr std::size_t kMaxPow2Alignment = std::size_t{1}
                                          << (std::numeric_limits<std::size_t>::digits - 1);

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
struct alignas(64) AtomicTagCounters {
    std::atomic<std::size_t> current_bytes{0};
    std::atomic<std::size_t> peak_bytes{0};
    std::atomic<std::uint64_t> allocations{0};
    std::atomic<std::uint64_t> frees{0};
    std::atomic<std::size_t> budget_bytes{0};
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

std::array<AtomicTagCounters, kTagCount>& tag_table() noexcept {
    static std::array<AtomicTagCounters, kTagCount> table{};
    return table;
}

std::size_t tag_index(MemoryTag tag) noexcept {
    const auto idx = static_cast<std::size_t>(tag);
    return idx < kTagCount ? idx : 0U;
}

std::optional<std::size_t> checked_alignment(std::size_t alignment,
                                             std::size_t min_align) noexcept {
    if (alignment > kMaxPow2Alignment) {
        return std::nullopt;
    }
    const std::size_t clamped = std::max(alignment, min_align);
    return std::bit_ceil(clamped);
}

std::optional<std::size_t> checked_align_up(std::size_t value, std::size_t alignment) noexcept {
    const std::size_t mask = alignment - 1U;
    if (value > std::numeric_limits<std::size_t>::max() - mask) {
        return std::nullopt;
    }
    return (value + mask) & ~mask;
}

std::byte* alloc_aligned_raw(std::size_t bytes, std::size_t alignment) noexcept {
    if (bytes == 0) {
        return nullptr;
    }
    const auto align_opt = checked_alignment(alignment, alignof(void*));
    if (!align_opt) {
        return nullptr;
    }
    const std::size_t align = *align_opt;
    const auto rounded_opt = checked_align_up(bytes, align);
    if (!rounded_opt || *rounded_opt == 0) {
        return nullptr;
    }
    const std::size_t rounded = *rounded_opt;
#ifdef _WIN32
    return static_cast<std::byte*>(_aligned_malloc(rounded, align));
#else
    void* ptr = nullptr;
    if (posix_memalign(&ptr, align, rounded) != 0) {
        return nullptr;
    }
    return static_cast<std::byte*>(ptr);
#endif
}

void free_aligned_raw(void* ptr) noexcept {
    if (ptr == nullptr) {
        return;
    }
#ifdef _WIN32
    _aligned_free(ptr);
#else
    std::free(ptr);
#endif
}

std::size_t query_os_page_size() noexcept {
#ifdef _WIN32
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return info.dwPageSize > 0 ? static_cast<std::size_t>(info.dwPageSize) : 4096U;
#elif !defined(__EMSCRIPTEN__)
    const long sz = sysconf(_SC_PAGESIZE);
    return sz > 0 ? static_cast<std::size_t>(sz) : 4096U;
#else
    return 4096U;
#endif
}

}

std::string_view memory_tag_name(MemoryTag tag) noexcept {
    switch (tag) {
    case MemoryTag::Core:
        return "core";
    case MemoryTag::Asset:
        return "asset";
    case MemoryTag::World:
        return "world";
    case MemoryTag::Scene3D:
        return "scene3d";
    case MemoryTag::Render:
        return "render";
    case MemoryTag::Physics:
        return "physics";
    case MemoryTag::Audio:
        return "audio";
    case MemoryTag::Ui:
        return "ui";
    case MemoryTag::Script:
        return "script";
    case MemoryTag::Temp:
        return "temp";
    case MemoryTag::Count:
        break;
    }
    return "unknown";
}

void record_allocation(MemoryTag tag, std::size_t bytes) noexcept {
    if (bytes == 0) {
        return;
    }
    AtomicTagCounters& entry = tag_table()[tag_index(tag)];
    const std::size_t after =
        entry.current_bytes.fetch_add(bytes, std::memory_order_relaxed) + bytes;
    entry.allocations.fetch_add(1, std::memory_order_relaxed);
    std::size_t peak = entry.peak_bytes.load(std::memory_order_relaxed);
    while (after > peak &&
           !entry.peak_bytes.compare_exchange_weak(peak, after, std::memory_order_relaxed)) {
    }
}

void record_deallocation(MemoryTag tag, std::size_t bytes) noexcept {
    if (bytes == 0) {
        return;
    }
    AtomicTagCounters& entry = tag_table()[tag_index(tag)];
    std::size_t cur = entry.current_bytes.load(std::memory_order_relaxed);
    while (true) {
        const std::size_t next = cur >= bytes ? cur - bytes : 0U;
        if (entry.current_bytes.compare_exchange_weak(cur, next, std::memory_order_relaxed)) {
            break;
        }
    }
    entry.frees.fetch_add(1, std::memory_order_relaxed);
}

void set_memory_budget(MemoryTag tag, std::size_t budget_bytes) noexcept {
    tag_table()[tag_index(tag)].budget_bytes.store(budget_bytes, std::memory_order_relaxed);
}

MemoryTagStats memory_stats(MemoryTag tag) noexcept {
    const AtomicTagCounters& entry = tag_table()[tag_index(tag)];
    return MemoryTagStats{
        .current_bytes = entry.current_bytes.load(std::memory_order_relaxed),
        .peak_bytes = entry.peak_bytes.load(std::memory_order_relaxed),
        .allocations = entry.allocations.load(std::memory_order_relaxed),
        .frees = entry.frees.load(std::memory_order_relaxed),
        .budget_bytes = entry.budget_bytes.load(std::memory_order_relaxed),
    };
}

bool memory_over_budget(MemoryTag tag) noexcept {
    const MemoryTagStats st = memory_stats(tag);
    return st.budget_bytes > 0 && st.current_bytes > st.budget_bytes;
}

LinearAllocator::LinearAllocator(std::size_t capacity_bytes, MemoryTag tag)
    : capacity_(capacity_bytes), tag_(tag) {
    if (capacity_bytes > 0) {
        buffer_ = alloc_aligned_raw(capacity_bytes, alignof(std::max_align_t));
        if (buffer_ != nullptr) {
            record_allocation(tag_, capacity_);
        } else {
            capacity_ = 0;
        }
    }
}

LinearAllocator::~LinearAllocator() {
    if (buffer_ != nullptr) {
        free_aligned_raw(buffer_);
        record_deallocation(tag_, capacity_);
    }
}

LinearAllocator::LinearAllocator(LinearAllocator&& other) noexcept
    : buffer_(other.buffer_), capacity_(other.capacity_), offset_(other.offset_),
      high_water_(other.high_water_), tag_(other.tag_) {
    other.buffer_ = nullptr;
    other.capacity_ = 0;
    other.offset_ = 0;
    other.high_water_ = 0;
}

LinearAllocator& LinearAllocator::operator=(LinearAllocator&& other) noexcept {
    if (this != &other) {
        if (buffer_ != nullptr) {
            free_aligned_raw(buffer_);
            record_deallocation(tag_, capacity_);
        }
        buffer_ = other.buffer_;
        capacity_ = other.capacity_;
        offset_ = other.offset_;
        high_water_ = other.high_water_;
        tag_ = other.tag_;
        other.buffer_ = nullptr;
        other.capacity_ = 0;
        other.offset_ = 0;
        other.high_water_ = 0;
    }
    return *this;
}

void* LinearAllocator::allocate(std::size_t size_bytes, std::size_t alignment) noexcept {
    if (buffer_ == nullptr || size_bytes == 0) {
        return nullptr;
    }
    const auto align_opt = checked_alignment(alignment, 1U);
    if (!align_opt) {
        return nullptr;
    }
    const std::size_t align = *align_opt;
    const auto cur_addr = reinterpret_cast<std::uintptr_t>(buffer_ + offset_);
    const auto misalign = static_cast<std::size_t>(cur_addr & (align - 1U));
    const std::size_t pad = misalign == 0U ? 0U : (align - misalign);
    if (pad > capacity_ - offset_ || size_bytes > (capacity_ - offset_) - pad) {
        return nullptr;
    }
    const std::size_t start = offset_ + pad;
    offset_ = start + size_bytes;
    high_water_ = std::max(high_water_, offset_);
    return static_cast<void*>(buffer_ + start);
}

void LinearAllocator::reset() noexcept {
    offset_ = 0;
}

PoolAllocator::PoolAllocator(std::size_t block_size, std::size_t blocks_per_chunk,
                             std::size_t alignment, MemoryTag tag)
    : blocks_per_chunk_(std::max<std::size_t>(1U, blocks_per_chunk)), tag_(tag) {
    const auto align_opt = checked_alignment(alignment, alignof(void*));
    if (!align_opt) {
        alignment_ = alignof(void*);
        block_size_ = 0;
        return;
    }
    alignment_ = *align_opt;
    const std::size_t min_size = std::max(block_size, sizeof(FreeNode));
    const auto aligned_block = checked_align_up(min_size, alignment_);
    if (!aligned_block || *aligned_block == 0 ||
        blocks_per_chunk_ > std::numeric_limits<std::size_t>::max() / *aligned_block) {
        block_size_ = 0;
        return;
    }
    block_size_ = *aligned_block;
}

PoolAllocator::~PoolAllocator() {
    release_all();
}

PoolAllocator::PoolAllocator(PoolAllocator&& other) noexcept
    : block_size_(other.block_size_), blocks_per_chunk_(other.blocks_per_chunk_),
      alignment_(other.alignment_), tag_(other.tag_), chunks_(std::move(other.chunks_)),
      free_head_(other.free_head_), allocated_(other.allocated_) {
    other.free_head_ = nullptr;
    other.allocated_ = 0;
}

PoolAllocator& PoolAllocator::operator=(PoolAllocator&& other) noexcept {
    if (this != &other) {
        release_all();
        block_size_ = other.block_size_;
        blocks_per_chunk_ = other.blocks_per_chunk_;
        alignment_ = other.alignment_;
        tag_ = other.tag_;
        chunks_ = std::move(other.chunks_);
        free_head_ = other.free_head_;
        allocated_ = other.allocated_;
        other.free_head_ = nullptr;
        other.allocated_ = 0;
    }
    return *this;
}

bool PoolAllocator::grow() {
    if (block_size_ == 0 ||
        blocks_per_chunk_ > std::numeric_limits<std::size_t>::max() / block_size_) {
        return false;
    }
    const std::size_t chunk_bytes = block_size_ * blocks_per_chunk_;
    chunks_.reserve(chunks_.size() + 1U);
    std::byte* chunk = alloc_aligned_raw(chunk_bytes, alignment_);
    if (chunk == nullptr) {
        return false;
    }
    chunks_.push_back(chunk);
    record_allocation(tag_, chunk_bytes);
    for (std::size_t i = blocks_per_chunk_; i > 0; --i) {
        auto* node = reinterpret_cast<FreeNode*>(chunk + ((i - 1U) * block_size_));
        node->next = free_head_;
        free_head_ = node;
    }
    return true;
}

void* PoolAllocator::allocate() {
    if (free_head_ == nullptr && !grow()) {
        return nullptr;
    }
    FreeNode* node = free_head_;
    free_head_ = node->next;
    ++allocated_;
    return static_cast<void*>(node);
}

void PoolAllocator::deallocate(void* ptr) noexcept {
    if (ptr == nullptr) {
        return;
    }
    SLASH_ASSERT(allocated_ > 0, "PoolAllocator::deallocate called with no live blocks");
    auto* node = static_cast<FreeNode*>(ptr);
    node->next = free_head_;
    free_head_ = node;
    --allocated_;
}

void PoolAllocator::reset() noexcept {
    free_head_ = nullptr;
    allocated_ = 0;
    for (std::byte* chunk : chunks_) {
        for (std::size_t i = blocks_per_chunk_; i > 0; --i) {
            auto* node = reinterpret_cast<FreeNode*>(chunk + ((i - 1U) * block_size_));
            node->next = free_head_;
            free_head_ = node;
        }
    }
}

void PoolAllocator::release_all() noexcept {
    const std::size_t chunk_bytes =
        block_size_ > 0 ? block_size_ * blocks_per_chunk_ : std::size_t{0};
    for (std::byte* chunk : chunks_) {
        free_aligned_raw(chunk);
        record_deallocation(tag_, chunk_bytes);
    }
    chunks_.clear();
    free_head_ = nullptr;
    allocated_ = 0;
}

VirtualArena::~VirtualArena() {
    release();
}

VirtualArena::VirtualArena(VirtualArena&& other) noexcept
    : base_(other.base_), reserved_(other.reserved_), committed_(other.committed_),
      offset_(other.offset_), high_water_(other.high_water_), page_size_(other.page_size_),
      tag_(other.tag_), os_backed_(other.os_backed_) {
    other.base_ = nullptr;
    other.reserved_ = 0;
    other.committed_ = 0;
    other.offset_ = 0;
    other.high_water_ = 0;
    other.os_backed_ = false;
}

VirtualArena& VirtualArena::operator=(VirtualArena&& other) noexcept {
    if (this != &other) {
        release();
        base_ = other.base_;
        reserved_ = other.reserved_;
        committed_ = other.committed_;
        offset_ = other.offset_;
        high_water_ = other.high_water_;
        page_size_ = other.page_size_;
        tag_ = other.tag_;
        os_backed_ = other.os_backed_;
        other.base_ = nullptr;
        other.reserved_ = 0;
        other.committed_ = 0;
        other.offset_ = 0;
        other.high_water_ = 0;
        other.os_backed_ = false;
    }
    return *this;
}

Result<VirtualArena> VirtualArena::reserve(std::size_t reserve_bytes, MemoryTag tag) {
    if (reserve_bytes == 0) {
        return make_error(ErrorCode::InvalidArgument, "VirtualArena reserve size must be non-zero");
    }
    VirtualArena arena;
    arena.page_size_ = query_os_page_size();
    const auto rounded = checked_align_up(reserve_bytes, arena.page_size_);
    if (!rounded || *rounded == 0) {
        return make_error(ErrorCode::InvalidArgument, "VirtualArena reserve size overflows");
    }
    arena.reserved_ = *rounded;
    arena.tag_ = tag;

#ifdef _WIN32
    void* mem = VirtualAlloc(nullptr, arena.reserved_, MEM_RESERVE, PAGE_NOACCESS);
    if (mem == nullptr) {
        return make_error(ErrorCode::PlatformFailure, "VirtualAlloc reserve failed");
    }
    arena.base_ = static_cast<std::byte*>(mem);
    arena.os_backed_ = true;
#elif !defined(__EMSCRIPTEN__)
    void* mem = mmap(nullptr, arena.reserved_, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        return make_error(ErrorCode::PlatformFailure, "mmap virtual reservation failed");
    }
    arena.base_ = static_cast<std::byte*>(mem);
    arena.os_backed_ = true;
#else
    arena.base_ = alloc_aligned_raw(arena.reserved_, arena.page_size_);
    if (arena.base_ == nullptr) {
        return make_error(ErrorCode::PlatformFailure, "VirtualArena fallback allocation failed");
    }
    arena.committed_ = arena.reserved_;
    arena.os_backed_ = false;
    record_allocation(arena.tag_, arena.committed_);
#endif
    return arena;
}

bool VirtualArena::commit_up_to(std::size_t needed_bytes) {
    if (needed_bytes <= committed_) {
        return true;
    }
    if (needed_bytes > reserved_) {
        return false;
    }
    const auto aligned_target = checked_align_up(needed_bytes, page_size_);
    if (!aligned_target) {
        return false;
    }
    const std::size_t target = std::min(*aligned_target, reserved_);
    const std::size_t delta = target - committed_;
#ifdef _WIN32
    if (VirtualAlloc(base_ + committed_, delta, MEM_COMMIT, PAGE_READWRITE) == nullptr) {
        return false;
    }
#elif !defined(__EMSCRIPTEN__)
    if (mprotect(base_ + committed_, delta, PROT_READ | PROT_WRITE) != 0) {
        return false;
    }
#endif
    committed_ = target;
    record_allocation(tag_, delta);
    return true;
}

void* VirtualArena::allocate(std::size_t size_bytes, std::size_t alignment) {
    if (base_ == nullptr || size_bytes == 0) {
        return nullptr;
    }
    const auto align_opt = checked_alignment(alignment, 1U);
    if (!align_opt) {
        return nullptr;
    }
    const std::size_t align = *align_opt;
    const auto cur_addr = reinterpret_cast<std::uintptr_t>(base_ + offset_);
    const auto misalign = static_cast<std::size_t>(cur_addr & (align - 1U));
    const std::size_t pad = misalign == 0U ? 0U : (align - misalign);
    if (pad > reserved_ - offset_ || size_bytes > (reserved_ - offset_) - pad) {
        return nullptr;
    }
    const std::size_t start = offset_ + pad;
    const std::size_t end = start + size_bytes;
    if (!commit_up_to(end)) {
        return nullptr;
    }
    offset_ = end;
    high_water_ = std::max(high_water_, offset_);
    return static_cast<void*>(base_ + start);
}

void VirtualArena::reset(bool decommit) {
    offset_ = 0;
    if (!decommit || !os_backed_ || base_ == nullptr || committed_ == 0) {
        return;
    }
    bool decommitted = false;
#ifdef _WIN32
    decommitted = VirtualFree(base_, committed_, MEM_DECOMMIT) != 0;
#elif !defined(__EMSCRIPTEN__)
    (void)madvise(base_, committed_, MADV_DONTNEED);
    decommitted = mprotect(base_, committed_, PROT_NONE) == 0;
#endif
    if (decommitted) {
        record_deallocation(tag_, committed_);
        committed_ = 0;
    }
}

void VirtualArena::release() noexcept {
    if (base_ == nullptr) {
        return;
    }
    if (committed_ > 0) {
        record_deallocation(tag_, committed_);
    }
    if (os_backed_) {
#ifdef _WIN32
        VirtualFree(base_, 0, MEM_RELEASE);
#elif !defined(__EMSCRIPTEN__)
        munmap(base_, reserved_);
#endif
    } else {
        free_aligned_raw(base_);
    }
    base_ = nullptr;
    reserved_ = 0;
    committed_ = 0;
    offset_ = 0;
    high_water_ = 0;
    os_backed_ = false;
}

}
