#pragma once

#include "slash/core/json.hpp"

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace slash::jobs {

using TaskId = std::uint64_t;
using GroupId = std::uint64_t;

inline constexpr int kMaxThreads = 63;

class Pool {
public:
    explicit Pool(int threads);
    ~Pool();

    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;
    Pool(Pool&&) = delete;
    Pool& operator=(Pool&&) = delete;

    [[nodiscard]] int thread_count() const noexcept { return static_cast<int>(threads_.size()); }

    TaskId add_task(std::function<void()> task);
    [[nodiscard]] bool is_task_completed(TaskId id) const;
    void wait_for_task_completion(TaskId id);

    GroupId add_group_task(std::function<void(std::size_t)> task, std::size_t elements,
                           int tasks_needed = -1);
    [[nodiscard]] bool is_group_task_completed(GroupId id) const;
    [[nodiscard]] std::size_t group_processed_element_count(GroupId id) const;
    void wait_for_group_task_completion(GroupId id);

    void parallel_for(std::size_t elements, const std::function<void(std::size_t)>& task);

    [[nodiscard]] int thread_index() const noexcept;

private:
    struct Task;
    struct Group;
    struct Item {
        std::shared_ptr<Task> task;
        std::shared_ptr<Group> group;
    };

    void work(int index);
    void run(const Item& item);
    void run_group(Group& group);

    std::vector<std::thread> threads_;
    mutable std::mutex mutex_;
    std::condition_variable queued_;
    std::condition_variable finished_;
    std::deque<Item> queue_;
    std::unordered_map<TaskId, std::shared_ptr<Task>> tasks_;
    std::unordered_map<GroupId, std::shared_ptr<Group>> groups_;
    std::uint64_t next_id_ = 1;
    bool stopping_ = false;
};

[[nodiscard]] int thread_count_for(int max_threads);

Pool& shared();
bool configure(int max_threads);

[[nodiscard]] json::Value settings_schema();
[[nodiscard]] int parse_max_threads(const json::Value& threading);

}
