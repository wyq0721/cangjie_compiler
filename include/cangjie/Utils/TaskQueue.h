// Copyright (c) Huawei Technologies Co., Ltd. 2025. All rights reserved.
// This source file is part of the Cangjie project, licensed under Apache-2.0
// with Runtime Library Exception.
//
// See https://cangjie-lang.cn/pages/LICENSE for license information.

/**
 * @file
 *
 * This file declares some utility functions for Concurrent Task Queue.
 */

#ifndef CANGJIE_UTILS_TASKQUEUE_H
#define CANGJIE_UTILS_TASKQUEUE_H

#include <exception>
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#include <thread>
#include <utility>
#include "cangjie/Utils/CheckUtils.h"

namespace Cangjie::Utils {

template <typename TRes> using TaskResult = std::future<TRes>;

struct Task {
public:
    template <typename F> explicit Task(F&& fn, uint64_t priority) : fn(std::forward<F>(fn)), priority(priority)
    {
    }

    void operator()() const
    {
        fn();
    }

    bool operator<(const Task& other) const
    {
        return priority < other.priority;
    }

private:
    std::function<void()> fn;
    uint64_t priority; /**< A larger value indicates a higher priority. **/
};

/**
 * A heuristic parallel task queue. Each task needs to be created with a
 * specified weight. Each available thread selects the task at the head
 * of the queue from the task queue to execute. This means tasks with
 * higher weights can always be executed with higher priority.
 *
 * Note that **adding tasks** and **executing tasks** are phased and it
 * is not allowed to add tasks again after TaskQueue starts to execute.
 * Therefore, make sure all tasks have been added before TaskQueue is
 * executed. Otherwise, unintended behavior may occur.
 *
 * @tparam TRes The type of task result
 */
class TaskQueue {
public:
    /**
     * When the value of `threadsNum` is 0, the value of `threadsNum` is
     * changed to 1 to prevent queue tasks from having no executors.
     */
    explicit TaskQueue(size_t threadsNum) : threadsNum(threadsNum > 0 ? threadsNum : 1)
    {
    }

    ~TaskQueue()
    {
        threads.clear();
    }

    /**
     * Add a task into the queue. This is not a concurrency-safe method.
     * @tparam TRes The result type of the task.
     * @param fn Function to be executed by the task.
     * @param priority Priority of the task.
     * @return A place where stores the result of the task.
     * If the task throws, waiting for the queue rethrows the exception, even when the result is discarded.
     */
    template <typename TRes> TaskResult<TRes> AddTask(const std::function<TRes()>& fn, uint64_t priority = 0U)
    {
        CJC_ASSERT(!isStarted && "Do not add new tasks while executing.");
#ifndef CANGJIE_ENABLE_GCOV
        auto task = std::make_shared<std::packaged_task<TRes()>>([this, fn]() -> TRes {
            try {
                return fn();
            } catch (...) {
                RecordException(std::current_exception());
                throw;
            }
        });
#else
        // Exceptions are disabled in coverage builds.
        auto task = std::make_shared<std::packaged_task<TRes()>>(fn);
#endif
        TaskResult<TRes> res = task->get_future();
        tasks.emplace([task]() mutable { (*task)(); }, priority);
        return res;
    }

    /**
     * Create threads and start executing tasks in the queue asynchronously
     * in the background.
     */
    void RunInBackground()
    {
        if (tasks.empty()) {
            return;
        }
        CreateThreads();
    }

    /**
     * Waiting for all threads to complete the tasks. Then rethrow the first exception thrown by a task, if any.
     */
    void WaitForAllTasksCompleted()
    {
        for (auto& thread : threads) {
            if (thread.joinable()) {
                thread.join();
            }
        }
        threads.clear();
        if (firstException) {
            std::rethrow_exception(std::exchange(firstException, nullptr));
        }
    }

    /**
     * Create threads to start asynchronously executing tasks in the queue and
     * waiting for all threads to complete the tasks.
     * Note: it will block the main thread, and rethrow the first exception thrown by a task, if any.
     */
    void RunAndWaitForAllTasksCompleted()
    {
        if (tasks.empty()) {
            return;
        }
        CreateThreads();
        WaitForAllTasksCompleted();
    }

private:
    void CreateThreads()
    {
        isStarted = true;
        auto fixedThreadsNum = std::min(tasks.size(), threadsNum);
        for (size_t threadIdx = 0; threadIdx < fixedThreadsNum; ++threadIdx) {
            (void)threads.emplace_back([this] { DoTask(); });
        }
    }

    void DoTask()
    {
        // Once the thread is idle, it selects the task at the head of the queue to execute.
        while (true) {
            std::unique_lock<std::mutex> lock(mutex);
            // No remaining tasks. Thread exits polling.
            if (tasks.empty()) {
                return;
            }
            Task task = tasks.top();
            tasks.pop();
            lock.unlock();
            task();
        }
    }

    void RecordException(std::exception_ptr exception)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!firstException) {
            firstException = std::move(exception);
        }
    }

    std::priority_queue<Task> tasks;
    std::mutex mutex;
    std::exception_ptr firstException;
    size_t threadsNum;
    std::vector<std::thread> threads;
    bool isStarted = false;
};
} // namespace Cangjie::Utils
#endif
