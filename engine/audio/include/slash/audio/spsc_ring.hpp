#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

namespace slash::audio {

namespace detail {

[[nodiscard]] constexpr std::optional<std::size_t>
try_next_power_of_two(std::size_t value,
                      std::size_t max_value = std::numeric_limits<std::size_t>::max()) noexcept {
    if (value == 0) {
        return std::size_t{0};
    }
    if (value > max_value) {
        return std::nullopt;
    }
    std::size_t power = 1;
    while (power < value) {
        if (power > (std::numeric_limits<std::size_t>::max() >> 1U)) {
            return std::nullopt;
        }
        const std::size_t next = power << 1U;
        if (next > max_value) {
            return std::nullopt;
        }
        power = next;
    }
    return power;
}

[[nodiscard]] constexpr std::size_t next_power_of_two(std::size_t value) noexcept {
    return try_next_power_of_two(value).value_or(0);
}

}

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif

template <typename T>
class SpscRing {
public:
    explicit SpscRing(std::size_t min_capacity)
        : capacity_(checked_capacity(min_capacity)), mask_(capacity_ > 0 ? capacity_ - 1 : 0),
          buffer_(capacity_) {
        static_assert(!std::is_same_v<std::remove_cv_t<T>, bool>);
        static_assert(std::is_default_constructible_v<T>);
        static_assert(std::is_trivially_copyable_v<T>);
        static_assert(std::atomic<std::size_t>::is_always_lock_free);
        static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    }

    static constexpr std::size_t max_capacity() noexcept {
        const std::size_t limit =
            (std::size_t{1} << (std::numeric_limits<std::size_t>::digits - 1));
        const std::size_t vec_max = std::vector<T>().max_size();
        return std::min(limit, vec_max);
    }

    ~SpscRing() = default;
    SpscRing(const SpscRing&) = delete;
    SpscRing& operator=(const SpscRing&) = delete;
    SpscRing(SpscRing&&) = delete;
    SpscRing& operator=(SpscRing&&) = delete;

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

    [[nodiscard]] std::size_t available_read() const noexcept {
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t head = head_.load(std::memory_order_acquire);
        return head - tail;
    }

    [[nodiscard]] std::size_t available_write() const noexcept {
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t head = head_.load(std::memory_order_acquire);
        const std::size_t used = head - tail;
        return used >= capacity_ ? 0 : capacity_ - used;
    }

    [[nodiscard]] bool empty() const noexcept { return available_read() == 0; }

    bool try_push(const T& item) {
        if (capacity_ == 0) {
            return false;
        }
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        if (head - tail >= capacity_) {
            return false;
        }
        buffer_[head & mask_] = item;
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    bool try_pop(T& item) {
        if (capacity_ == 0) {
            return false;
        }
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        if (head == tail) {
            return false;
        }
        item = buffer_[tail & mask_];
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    std::size_t push(std::span<const T> items) {
        if (capacity_ == 0 || items.empty()) {
            return 0;
        }
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t space = capacity_ - (head - tail);
        const std::size_t count = std::min(items.size(), space);
        if (count == 0) {
            return 0;
        }
        const std::size_t first_pos = head & mask_;
        const std::size_t first = std::min(count, capacity_ - first_pos);
        auto out = std::span<T>(buffer_);
        std::copy_n(items.begin(), static_cast<std::ptrdiff_t>(first),
                    out.subspan(first_pos).begin());
        if (count > first) {
            std::copy_n(items.subspan(first).begin(), static_cast<std::ptrdiff_t>(count - first),
                        out.begin());
        }
        head_.store(head + count, std::memory_order_release);
        return count;
    }

    std::size_t pop(std::span<T> items) {
        if (capacity_ == 0 || items.empty()) {
            return 0;
        }
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        const std::size_t avail = head - tail;
        const std::size_t count = std::min(items.size(), avail);
        if (count == 0) {
            return 0;
        }
        const std::size_t first_pos = tail & mask_;
        const std::size_t first = std::min(count, capacity_ - first_pos);
        auto in = std::span<const T>(buffer_);
        std::copy_n(in.subspan(first_pos).begin(), static_cast<std::ptrdiff_t>(first),
                    items.begin());
        if (count > first) {
            std::copy_n(in.begin(), static_cast<std::ptrdiff_t>(count - first),
                        items.subspan(first).begin());
        }
        tail_.store(tail + count, std::memory_order_release);
        return count;
    }

    void clear() noexcept {
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
    }

private:
    static std::size_t checked_capacity(std::size_t min_capacity) noexcept {
        return detail::try_next_power_of_two(min_capacity, max_capacity()).value_or(0);
    }

    alignas(64) std::atomic<std::size_t> head_{0};
    std::size_t capacity_ = 0;
    std::size_t mask_ = 0;
    std::vector<T> buffer_;
    alignas(64) std::atomic<std::size_t> tail_{0};
};

#ifdef _MSC_VER
#pragma warning(pop)
#endif

}
