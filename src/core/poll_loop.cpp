#include "core/poll_loop.h"
#include <algorithm>
#include <utility>

PollLoop::Id PollLoop::watch(Probe probe, Callback callback) {
    Id id = next_++;
    tasks_.push_back({id, std::move(probe), std::move(callback)});
    return id;
}
void PollLoop::cancel(Id id) {
    tasks_.erase(std::remove_if(tasks_.begin(), tasks_.end(),
        [id](const Task& t) { return t.id == id; }), tasks_.end());
}
void PollLoop::clear() { tasks_.clear(); }
void PollLoop::poll() {
    // Take a snapshot of IDs so callbacks may add or cancel tasks safely.
    std::vector<Id> ids;
    for (const auto& t : tasks_) ids.push_back(t.id);
    for (Id id : ids) {
        auto it = std::find_if(tasks_.begin(), tasks_.end(),
            [id](const Task& t) { return t.id == id; });
        if (it == tasks_.end()) continue;
        auto probe = it->probe;
        State state = probe();
        if (state == State::Pending) continue;
        it = std::find_if(tasks_.begin(), tasks_.end(),
            [id](const Task& t) { return t.id == id; });
        if (it == tasks_.end()) continue;
        auto callback = std::move(it->callback);
        tasks_.erase(it);
        if (state == State::Ready && callback) callback();
    }
}
