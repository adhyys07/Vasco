#pragma once
#include <cstdint>
#include <functional>
#include <vector>

// Polling and callbacks run on the owning thread. A probe must never block.
class PollLoop {
public:
    using Id = uint64_t;
    enum class State { Pending, Ready, Cancelled };
    using Probe = std::function<State()>;
    using Callback = std::function<void()>;
    Id watch(Probe probe, Callback callback);
    void cancel(Id id);
    void poll();
    void clear();
    bool empty() const { return tasks_.empty(); }
private:
    struct Task { Id id; Probe probe; Callback callback; };
    std::vector<Task> tasks_;
    Id next_ = 1;
};
