#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace vcs {

// One shared context, one GUI grid. try_lock alone can miss every gap between
// decoder submissions. Once the grid is overdue, workers arriving at the head
// of the mutex queue briefly stand aside *before* touching the context.
class GridHandoff {
public:
    bool request() { return !pending_.exchange(true, std::memory_order_relaxed); }

    bool finish() {
        if (!pending_.exchange(false, std::memory_order_relaxed)) return false;
        changed_.notify_all();
        return true;
    }

    // Only on outermost producer entry. Always returns owning the same mutex.
    // The timeout limits the offer, not the subsequent mutex acquisition.
    bool offer(std::unique_lock<std::recursive_mutex>& lock) {
        if (!pending_.load(std::memory_order_relaxed)) return false;
        const bool served = changed_.wait_for(lock, std::chrono::milliseconds(6), [this] {
            return !pending_.load(std::memory_order_relaxed);
        });
        if (!served) finish(); // GUI hidden, paused or in shutdown: fail open.
        return true;
    }

private:
    std::atomic<bool> pending_{false};
    std::condition_variable_any changed_;
};

} // namespace vcs
