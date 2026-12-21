#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <span>
#include <type_traits>
#include <vector>

namespace slash::audio {

namespace detail {

[[nodiscard]] constexpr std::size_t next_power_of_two(std::size_t value) noexcept {
    if (value == 0) {
        return 0;
    }
    std::size_t power = 1;
    while (power < value) {
        const std::size_t next = power << 1U;
        if (next == 0) {
            return power;
        }
        power = next;
    }
    return power;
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
        : capacity_(detail::next_power_of_two(min_capacity)),
          mask_(capacity_ > 0 ? capacity_ - 1 : 0), buffer_(capacity_) {
        static_assert(std::is_default_constructible_v<T>);
        static_assert(std::is_copy_assignable_v<T>);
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
