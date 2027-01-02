#include "slash/core/jobs.hpp"

#include "slash/core/assert.hpp"
#include "slash/core/profile.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <string>
#include <utility>

#ifdef __APPLE__
#include <pthread.h>
#include <pthread/qos.h>
#elif defined(__linux__)
#include <pthread.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace slash::jobs {

struct Pool::Task {
    std::function<void()> run;
    std::atomic<bool> claimed{false};
    std::atomic<bool> done{false};
};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
struct Pool::Group {
    std::function<void(std::size_t)> run;
    std::size_t elements = 0;
    alignas(64) std::atomic<std::size_t> next{0};
    alignas(64) std::atomic<std::size_t> processed{0};
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

struct JobHandle::Node {
    std::function<void()> run;
    JobPriority priority = JobPriority::Normal;
    std::atomic<std::size_t> remaining_deps{0};
    std::atomic<bool> claimed{false};
    std::atomic<bool> done{false};
    std::mutex dep_mutex;
    std::vector<std::shared_ptr<Node>> dependents;
};

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4324)
#endif
struct alignas(64) Pool::WorkerQueue {
    mutable std::mutex mutex;
    std::deque<WorkItem> deque;

    void push_bottom(WorkItem item, std::atomic<std::size_t>& pending) {
        const std::scoped_lock lock(mutex);
        deque.push_back(std::move(item));
        pending.fetch_add(1, std::memory_order_release);
    }

    bool pop_bottom(WorkItem& out) {
        const std::scoped_lock lock(mutex);
        if (deque.empty()) {
            return false;
        }
        out = std::move(deque.back());
        deque.pop_back();
        return true;
    }

    bool steal_top(WorkItem& out) {
        const std::unique_lock lock(mutex, std::try_to_lock);
        if (!lock.owns_lock() || deque.empty()) {
            return false;
        }
        out = std::move(deque.front());
        deque.pop_front();
        return true;
    }
};
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace {

thread_local const Pool* t_pool = nullptr;
thread_local int t_index = 0;

constexpr bool kHasThreads =
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    false;
#else
    true;
#endif

void notify_one_locked(std::mutex& mutex, std::condition_variable& cv) {
    const std::scoped_lock lock(mutex);
    cv.notify_one();
}

void notify_all_locked(std::mutex& mutex, std::condition_variable& cv) {
    const std::scoped_lock lock(mutex);
    cv.notify_all();
}

void configure_worker_thread(int index) {
    const std::string name = "slash-worker-" + std::to_string(index);
#ifdef __APPLE__
    pthread_setname_np(name.c_str());
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);
#elif defined(__linux__) && defined(_GNU_SOURCE)
    pthread_setname_np(pthread_self(), name.substr(0, 15).c_str());
#elif defined(_WIN32)
    (void)name;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
#else
    (void)name;
#endif
}

struct Shared {
    std::mutex mutex;
    int max_threads = -1;
    Pool* pool = nullptr;
};

Shared& shared_state() {
    static Shared state;
    return state;
}

}

bool JobHandle::done() const noexcept {
    return node_ == nullptr || node_->done.load(std::memory_order_acquire);
}

void JobHandle::wait() const {
    if (pool_ != nullptr && node_ != nullptr) {
        pool_->wait_for_job(*this);
    }
}

Pool::Pool(int threads) {
    const int count = kHasThreads ? std::clamp(threads, 0, kMaxThreads) : 0;
    worker_queues_.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        worker_queues_.push_back(std::make_unique<WorkerQueue>());
    }
    threads_.reserve(static_cast<std::size_t>(count));
    for (int i = 1; i <= count; ++i) {
        threads_.emplace_back([this, i] { work(i); });
    }
}

Pool::~Pool() {
    {
        const std::scoped_lock lock(wake_mutex_);
        stopping_.store(true, std::memory_order_release);
    }
    queued_.notify_all();
    for (std::thread& thread : threads_) {
        thread.join();
    }
}

int Pool::thread_index() const noexcept {
    return t_pool == this ? t_index : 0;
}

void Pool::enqueue_item(WorkItem item, JobPriority priority) {
    const int idx = thread_index();
    if (idx > 0 && static_cast<std::size_t>(idx - 1) < worker_queues_.size() &&
        priority == JobPriority::Normal) {
        worker_queues_[static_cast<std::size_t>(idx - 1)]->push_bottom(std::move(item),
                                                                       pending_items_);
    } else {
        const std::scoped_lock lock(global_mutex_);
        if (priority == JobPriority::High) {
            high_queue_.push_back(std::move(item));
            high_pending_.fetch_add(1, std::memory_order_release);
        } else if (priority == JobPriority::Low) {
            low_queue_.push_back(std::move(item));
        } else {
            normal_queue_.push_back(std::move(item));
        }
        pending_items_.fetch_add(1, std::memory_order_release);
    }
    notify_one_locked(wake_mutex_, queued_);
}

bool Pool::try_run_one(int worker_idx) {
    WorkItem item;
    bool got = false;

    if (high_pending_.load(std::memory_order_acquire) > 0) {
        const std::scoped_lock lock(global_mutex_);
        if (!high_queue_.empty()) {
            item = std::move(high_queue_.front());
            high_queue_.pop_front();
            high_pending_.fetch_sub(1, std::memory_order_acq_rel);
            got = true;
        }
    }

    if (!got && worker_idx > 0 &&
        static_cast<std::size_t>(worker_idx - 1) < worker_queues_.size()) {
        got = worker_queues_[static_cast<std::size_t>(worker_idx - 1)]->pop_bottom(item);
    }

    if (!got) {
        const std::scoped_lock lock(global_mutex_);
        if (!high_queue_.empty()) {
            item = std::move(high_queue_.front());
            high_queue_.pop_front();
            high_pending_.fetch_sub(1, std::memory_order_acq_rel);
            got = true;
        } else if (!normal_queue_.empty()) {
            item = std::move(normal_queue_.front());
            normal_queue_.pop_front();
            got = true;
        } else if (!low_queue_.empty()) {
            item = std::move(low_queue_.front());
            low_queue_.pop_front();
            got = true;
        }
    }

    if (!got && !worker_queues_.empty()) {
        const std::size_t count = worker_queues_.size();
        const std::size_t start = worker_idx > 0 ? static_cast<std::size_t>(worker_idx) % count : 0;
        for (std::size_t step = 0; step < count; ++step) {
            const std::size_t victim = (start + step) % count;
            if (worker_idx > 0 && victim == static_cast<std::size_t>(worker_idx - 1)) {
                continue;
            }
            if (worker_queues_[victim]->steal_top(item)) {
                got = true;
                break;
            }
        }
    }

    if (!got) {
        return false;
    }
    pending_items_.fetch_sub(1, std::memory_order_acq_rel);
    dispatch_item(item);
    return true;
}

void Pool::work(int index) {
    t_pool = this;
    t_index = index;
    configure_worker_thread(index);
    SLASH_PROFILE_THREAD(("worker " + std::to_string(index)).c_str());

    while (true) {
        if (try_run_one(index)) {
            continue;
        }
        std::unique_lock lock(wake_mutex_);
        if (pending_items_.load(std::memory_order_acquire) > 0) {
            lock.unlock();
            std::this_thread::yield();
            continue;
        }
        queued_.wait(lock, [&] {
            return stopping_.load(std::memory_order_acquire) ||
                   pending_items_.load(std::memory_order_acquire) > 0;
        });
        if (stopping_.load(std::memory_order_acquire) &&
            pending_items_.load(std::memory_order_acquire) == 0) {
            return;
        }
    }
}

void Pool::dispatch_item(const WorkItem& item) {
    if (item.group != nullptr) {
        run_group(*item.group);
        return;
    }
    if (item.task != nullptr) {
        bool expected = false;
        if (item.task->claimed.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            item.task->run();
            item.task->done.store(true, std::memory_order_release);
            notify_all_locked(wake_mutex_, finished_);
        }
        return;
    }
    if (item.dag != nullptr) {
        bool expected = false;
        if (item.dag->claimed.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            item.dag->run();
            complete_dag_node(item.dag);
        }
    }
}

void Pool::complete_dag_node(const std::shared_ptr<JobHandle::Node>& root_node) {
    std::deque<std::shared_ptr<JobHandle::Node>> completed;
    completed.push_back(root_node);

    while (!completed.empty()) {
        const std::shared_ptr<JobHandle::Node> node = std::move(completed.front());
        completed.pop_front();

        std::vector<std::shared_ptr<JobHandle::Node>> ready_children;
        {
            const std::scoped_lock lock(node->dep_mutex);
            node->done.store(true, std::memory_order_release);
            ready_children.swap(node->dependents);
        }
        for (const auto& child : ready_children) {
            if (child->remaining_deps.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                if (threads_.empty()) {
                    bool expected = false;
                    if (child->claimed.compare_exchange_strong(expected, true,
                                                               std::memory_order_acq_rel)) {
                        child->run();
                        completed.push_back(child);
                    }
                } else {
                    enqueue_item({.task = nullptr, .group = nullptr, .dag = child},
                                 child->priority);
                }
            }
        }
    }
    notify_all_locked(wake_mutex_, finished_);
}

void Pool::run_group(Group& group) {
    while (true) {
        const std::size_t element = group.next.fetch_add(1, std::memory_order_relaxed);
        if (element >= group.elements) {
            return;
        }
        group.run(element);
        if (group.processed.fetch_add(1, std::memory_order_acq_rel) + 1 == group.elements) {
            notify_all_locked(wake_mutex_, finished_);
        }
    }
}

TaskId Pool::add_task(std::function<void()> task) {
    auto entry = std::make_shared<Task>();
    entry->run = std::move(task);
    TaskId id = 0;
    {
        const std::scoped_lock lock(registry_mutex_);
        id = next_id_++;
        tasks_.emplace(id, entry);
    }
    if (threads_.empty()) {
        entry->claimed.store(true, std::memory_order_release);
        entry->run();
        entry->done.store(true, std::memory_order_release);
        return id;
    }
    enqueue_item({.task = std::move(entry), .group = nullptr, .dag = nullptr}, JobPriority::Normal);
    return id;
}

bool Pool::is_task_completed(TaskId id) const {
    const std::scoped_lock lock(registry_mutex_);
    const auto found = tasks_.find(id);
    SLASH_ASSERT(found != tasks_.end(), "no such task, or it was already waited for");
    return found->second->done.load(std::memory_order_acquire);
}

void Pool::wait_for_task_completion(TaskId id) {
    std::shared_ptr<Task> task;
    {
        const std::scoped_lock lock(registry_mutex_);
        const auto found = tasks_.find(id);
        SLASH_ASSERT(found != tasks_.end(), "no such task, or it was already waited for");
        task = found->second;
        tasks_.erase(found);
    }
    bool expected = false;
    if (task->claimed.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        task->run();
        task->done.store(true, std::memory_order_release);
        notify_all_locked(wake_mutex_, finished_);
        return;
    }
    std::unique_lock lock(wake_mutex_);
    finished_.wait(lock, [&] { return task->done.load(std::memory_order_acquire); });
}

GroupId Pool::add_group_task(std::function<void(std::size_t)> task, std::size_t elements,
                             int tasks_needed) {
    auto group = std::make_shared<Group>();
    group->run = std::move(task);
    group->elements = elements;
    const std::size_t runners =
        std::min({tasks_needed < 0 ? threads_.size() : static_cast<std::size_t>(tasks_needed),
                  threads_.size(), elements});
    GroupId id = 0;
    {
        const std::scoped_lock lock(registry_mutex_);
        id = next_id_++;
        groups_.emplace(id, group);
    }
    if (runners == 0) {
        run_group(*group);
        return id;
    }
    {
        const std::scoped_lock lock(global_mutex_);
        for (std::size_t i = 0; i < runners; ++i) {
            normal_queue_.push_back({.task = nullptr, .group = group, .dag = nullptr});
        }
        pending_items_.fetch_add(runners, std::memory_order_release);
    }
    if (runners == 1) {
        notify_one_locked(wake_mutex_, queued_);
    } else {
        notify_all_locked(wake_mutex_, queued_);
    }
    return id;
}

bool Pool::is_group_task_completed(GroupId id) const {
    const std::scoped_lock lock(registry_mutex_);
    const auto found = groups_.find(id);
    SLASH_ASSERT(found != groups_.end(), "no such group task, or it was already waited for");
    return found->second->processed.load(std::memory_order_acquire) == found->second->elements;
}

std::size_t Pool::group_processed_element_count(GroupId id) const {
    const std::scoped_lock lock(registry_mutex_);
    const auto found = groups_.find(id);
    SLASH_ASSERT(found != groups_.end(), "no such group task, or it was already waited for");
    return found->second->processed.load(std::memory_order_acquire);
}

void Pool::wait_for_group_task_completion(GroupId id) {
    std::shared_ptr<Group> group;
    {
        const std::scoped_lock lock(registry_mutex_);
        const auto found = groups_.find(id);
        SLASH_ASSERT(found != groups_.end(), "no such group task, or it was already waited for");
        group = found->second;
        groups_.erase(found);
    }
    run_group(*group);
    std::unique_lock lock(wake_mutex_);
    finished_.wait(
        lock, [&] { return group->processed.load(std::memory_order_acquire) == group->elements; });
}

JobHandle Pool::add_job(std::function<void()> task, std::span<const JobHandle> dependencies,
                        JobPriority priority) {
    auto node = std::make_shared<JobHandle::Node>();
    node->run = std::move(task);
    node->priority = priority;
    node->remaining_deps.store(dependencies.size() + 1U, std::memory_order_relaxed);

    std::size_t already_done = 1U;
    for (const JobHandle& dep : dependencies) {
        if (!dep.valid()) {
            ++already_done;
            continue;
        }
        SLASH_ASSERT(dep.pool_ == this, "JobHandle dependency belongs to a different Pool");
        if (dep.node_->done.load(std::memory_order_acquire)) {
            ++already_done;
            continue;
        }
        const std::scoped_lock lock(dep.node_->dep_mutex);
        if (!dep.node_->done.load(std::memory_order_acquire)) {
            dep.node_->dependents.push_back(node);
        } else {
            ++already_done;
        }
    }

    if (node->remaining_deps.fetch_sub(already_done, std::memory_order_acq_rel) == already_done) {
        if (threads_.empty()) {
            node->claimed.store(true, std::memory_order_release);
            node->run();
            complete_dag_node(node);
        } else {
            enqueue_item({.task = nullptr, .group = nullptr, .dag = node}, priority);
        }
    }
    return {this, std::move(node)};
}

JobHandle Pool::after(std::span<const JobHandle> dependencies, std::function<void()> task,
                      JobPriority priority) {
    return add_job(std::move(task), dependencies, priority);
}

bool Pool::is_job_completed(const JobHandle& handle) const noexcept {
    return handle.done();
}

void Pool::wait_for_job(const JobHandle& handle) {
    if (!handle.valid()) {
        return;
    }
    SLASH_ASSERT(handle.pool_ == this, "JobHandle belongs to a different Pool");
    const int idx = thread_index();
    while (!handle.node_->done.load(std::memory_order_acquire)) {
        if (try_run_one(idx)) {
            continue;
        }
        std::unique_lock lock(wake_mutex_);
        if (handle.node_->done.load(std::memory_order_acquire)) {
            break;
        }
        if (pending_items_.load(std::memory_order_acquire) > 0) {
            lock.unlock();
            std::this_thread::yield();
            continue;
        }
        finished_.wait_for(lock, std::chrono::microseconds(200), [&] {
            return handle.node_->done.load(std::memory_order_acquire) ||
                   pending_items_.load(std::memory_order_acquire) > 0;
        });
    }
}

void Pool::parallel_for(std::size_t elements, const std::function<void(std::size_t)>& task) {
    if (threads_.empty() || elements < 2) {
        for (std::size_t i = 0; i < elements; ++i) {
            task(i);
        }
        return;
    }
    const GroupId id =
        add_group_task(task, elements, static_cast<int>(std::min(threads_.size(), elements - 1)));
    wait_for_group_task_completion(id);
}

int thread_count_for(int max_threads) {
    if (!kHasThreads) {
        return 0;
    }
    if (max_threads < 0) {
        max_threads = static_cast<int>(std::thread::hardware_concurrency());
    }
    return std::clamp(max_threads, 0, kMaxThreads);
}

Pool& shared() {
    Shared& state = shared_state();
    const std::scoped_lock lock(state.mutex);
    if (state.pool == nullptr) {
        state.pool = new Pool(thread_count_for(state.max_threads)); // NOLINT
    }
    return *state.pool;
}

bool configure(int max_threads) {
    Shared& state = shared_state();
    const std::scoped_lock lock(state.mutex);
    if (state.pool != nullptr) {
        return state.pool->thread_count() == thread_count_for(max_threads);
    }
    state.max_threads = max_threads;
    return true;
}

json::Value settings_schema() {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["description"] = "The job system.";
    json::Value& max_threads = schema["properties"]["max_threads"];
    max_threads["type"] = "integer";
    max_threads["minimum"] = -1;
    max_threads["maximum"] = kMaxThreads;
    max_threads["default"] = -1;
    max_threads["description"] =
        "Worker threads that threaded systems, particles and physics run on beside the main "
        "thread: -1 for one per CPU core, 0 to run everything on the main thread. Results are "
        "the same with any number.";
    return schema;
}

int parse_max_threads(const json::Value& threading) {
    const json::Value* max_threads = threading.find("max_threads");
    return max_threads != nullptr ? static_cast<int>(max_threads->as_int()) : -1;
}

}
