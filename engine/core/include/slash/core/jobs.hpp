#pragma once

#include "slash/core/json.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <unordered_map>
#include <vector>

namespace slash::jobs {

using TaskId = std::uint64_t;
using GroupId = std::uint64_t;

inline constexpr int kMaxThreads = 63;

enum class JobPriority : std::uint8_t {
    Low = 0,
    Normal = 1,
    High = 2,
};

class Pool;

class JobHandle {
public:
    JobHandle() = default;

    [[nodiscard]] bool valid() const noexcept { return node_ != nullptr; }
    [[nodiscard]] bool done() const noexcept;
    void wait() const;

private:
    friend class Pool;
    struct Node;
    JobHandle(Pool* pool, std::shared_ptr<Node> node) noexcept
        : pool_(pool), node_(std::move(node)) {}

    Pool* pool_ = nullptr;
    std::shared_ptr<Node> node_;
};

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

    JobHandle add_job(std::function<void()> task, std::span<const JobHandle> dependencies = {},
                      JobPriority priority = JobPriority::Normal);
    JobHandle after(std::span<const JobHandle> dependencies, std::function<void()> task,
                    JobPriority priority = JobPriority::Normal);
    [[nodiscard]] bool is_job_completed(const JobHandle& handle) const noexcept;
    void wait_for_job(const JobHandle& handle);

    void parallel_for(std::size_t elements, const std::function<void(std::size_t)>& task);

    [[nodiscard]] int thread_index() const noexcept;

private:
    friend class JobHandle;
    struct Task;
    struct Group;
    struct WorkItem {
        std::shared_ptr<Task> task;
        std::shared_ptr<Group> group;
        std::shared_ptr<JobHandle::Node> dag;
    };
    struct WorkerQueue;

    void work(int index);
    bool try_run_one(int worker_idx);
    void dispatch_item(const WorkItem& item);
    void enqueue_item(WorkItem item, JobPriority priority);
    void complete_dag_node(const std::shared_ptr<JobHandle::Node>& node);
    void run_group(Group& group);

    std::vector<std::unique_ptr<WorkerQueue>> worker_queues_;
    std::vector<std::thread> threads_;

    mutable std::mutex global_mutex_;
    std::deque<WorkItem> high_queue_;
    std::deque<WorkItem> normal_queue_;
    std::deque<WorkItem> low_queue_;

    mutable std::mutex registry_mutex_;
    std::unordered_map<TaskId, std::shared_ptr<Task>> tasks_;
    std::unordered_map<GroupId, std::shared_ptr<Group>> groups_;
    std::uint64_t next_id_ = 1;

    mutable std::mutex wake_mutex_;
    std::condition_variable queued_;
    std::condition_variable finished_;
    std::atomic<std::size_t> pending_items_{0};
    std::atomic<std::size_t> high_pending_{0};
    std::atomic<bool> stopping_{false};
};

[[nodiscard]] int thread_count_for(int max_threads);

Pool& shared();
bool configure(int max_threads);

[[nodiscard]] json::Value settings_schema();
[[nodiscard]] int parse_max_threads(const json::Value& threading);

}
