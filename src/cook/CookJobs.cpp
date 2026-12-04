#include "detail/Trace.h"
#include "cyprisme/cook/CookJobs.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace cyprisme {

u32 hardwareLaneCount() noexcept {
    const unsigned hw = std::thread::hardware_concurrency();
    return hw > 0u ? static_cast<u32>(hw) : 1u;
}

namespace {

/// One `run` call. Lives on the stack of `run`; every field is guarded by the pool mutex.
struct Batch {
    const std::function<void(u32)>* body = nullptr;
    u32 slots = 0;
    u32 next = 0;    ///< first slot nobody has taken
    u32 running = 0; ///< slots taken and not finished yet
};

} // namespace

struct CookThreadPool::State {
    std::mutex mutex;
    std::condition_variable work; ///< workers: a batch has free slots, or the pool stops
    std::condition_variable done; ///< `run`: a slot of some batch finished
    std::deque<Batch*> open;      ///< batches with free slots, oldest first
    bool stopping = false;
    bool spawnFailed = false;     ///< thread creation failed once: keep the threads there are
    u32 lanes = 1;
    std::vector<std::thread> threads;

    /// Threads are created when a `run` first needs them (a cook of a small mesh creates none),
    /// at most `lanes - 1`, and live until the pool is destroyed.
    void grow(u32 slots) {
        const std::size_t wanted = std::min<std::size_t>(lanes - 1u, slots - 1u);
        while (!spawnFailed && threads.size() < wanted) {
            try {
                threads.emplace_back([this]() { workerLoop(); });
            } catch (...) {
                spawnFailed = true; // resource exhaustion: fewer threads, same results
            }
        }
    }

    /// Takes the next slot of `batch` and runs it with the lock released. False if none was left.
    /// A batch leaves `open` when its last slot is taken, so no thread finds it once `run` returns.
    bool runOneSlot(std::unique_lock<std::mutex>& lock, Batch& batch) {
        if (batch.next >= batch.slots) {
            return false;
        }
        const u32 slot = batch.next++;
        ++batch.running;
        if (batch.next >= batch.slots) {
            const auto it = std::find(open.begin(), open.end(), &batch);
            if (it != open.end()) {
                open.erase(it);
            }
        }
        lock.unlock();
        (*batch.body)(slot);
        lock.lock();
        --batch.running;
        if (batch.running == 0u && batch.next >= batch.slots) {
            done.notify_all();
        }
        return true;
    }

    void workerLoop() {
        CYI_THREAD_NAME("Cyprisme.Cook.Worker");
        std::unique_lock<std::mutex> lock(mutex);
        while (true) {
            work.wait(lock, [this]() { return stopping || !open.empty(); });
            if (open.empty()) {
                return; // stopping, and nothing left to help with
            }
            (void)runOneSlot(lock, *open.front());
        }
    }
};

CookThreadPool::CookThreadPool(u32 lanes) : state_(std::make_unique<State>()) {
    state_->lanes = lanes == 0u ? hardwareLaneCount() : lanes;
}

CookThreadPool::~CookThreadPool() {
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->stopping = true;
    }
    state_->work.notify_all();
    for (auto& t : state_->threads) {
        t.join();
    }
}

u32 CookThreadPool::laneCount() const noexcept {
    return state_->lanes;
}

void CookThreadPool::run(u32 slots, const std::function<void(u32 slot)>& body) {
    if (slots == 0u) {
        return;
    }
    std::unique_lock<std::mutex> lock(state_->mutex);
    if (slots > 1u) {
        state_->grow(slots);
    }
    if (slots == 1u || state_->threads.empty()) {
        lock.unlock();
        for (u32 s = 0; s < slots; ++s) {
            body(s);
        }
        return;
    }
    Batch batch{};
    batch.body = &body;
    batch.slots = slots;
    state_->open.push_back(&batch);
    state_->work.notify_all();
    // The calling thread works too: a nested `run` (from a body) never waits for idle threads only.
    while (state_->runOneSlot(lock, batch)) {
    }
    state_->done.wait(lock, [&batch]() { return batch.running == 0u; });
}

} // namespace cyprisme
