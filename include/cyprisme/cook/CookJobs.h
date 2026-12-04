#pragma once

#include "cyprisme/core/Types.h"

#include <functional>
#include <memory>

namespace cyprisme {

/// What runs the parallel loops of a cook. A host with its own task system (Cyngine) implements it
/// and passes it in the settings (`CookSettings::jobs`, ...): Cyprisme then creates no thread.
/// Without one, a cook creates a `CookThreadPool` for its own duration (once, not per loop).
///
/// `run` calls `body(slot)` once for every slot in [0, slots), on several threads at once if it can,
/// and returns when all of them are done. `body` does not throw.
///
/// `run` is also called from inside a body: cook loops nest (the proxies are built next to the
/// meshlets, whose own loops run on the same jobs; a batch runs each mesh's loops inside its own).
/// An implementation must still make progress then, for example by letting the calling thread take
/// slots itself instead of only waiting for other threads.
///
/// The cooked bytes do not depend on the implementation, its lane count or its scheduling: every
/// loop writes one result per index.
class ICookJobs {
public:
    virtual ~ICookJobs() = default;
    /// How many slots are worth asking for: the number of threads that can work at the same time.
    [[nodiscard]] virtual u32 laneCount() const noexcept = 0;
    virtual void run(u32 slots, const std::function<void(u32 slot)>& body) = 0;
};

/// Cyprisme's own `ICookJobs`: up to `laneCount() - 1` threads, created when a `run` first needs
/// them (none for a small mesh whose loops stay on one slot) and joined by the destructor; the thread
/// calling `run` takes slots too, so nested `run` calls make progress. Keep one alive across several
/// cooks to avoid creating threads for each of them.
class CookThreadPool final : public ICookJobs {
public:
    /// `lanes`: 0 = hardware concurrency; 1 = no thread, every slot runs on the calling thread.
    /// The constructor creates no thread.
    explicit CookThreadPool(u32 lanes = 0);
    ~CookThreadPool() override;

    CookThreadPool(const CookThreadPool&) = delete;
    CookThreadPool& operator=(const CookThreadPool&) = delete;

    [[nodiscard]] u32 laneCount() const noexcept override;
    void run(u32 slots, const std::function<void(u32 slot)>& body) override;

private:
    struct State;
    std::unique_ptr<State> state_;
};

/// Number of hardware threads (at least 1).
[[nodiscard]] u32 hardwareLaneCount() noexcept;

} // namespace cyprisme
