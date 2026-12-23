#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include "net/url.h"

// Serializes values for postMessage, in both the page and its workers: JSON with tags for what
// JSON cannot carry (undefined, NaN, ArrayBuffers, typed arrays, Dates, Maps, Sets, Blobs).
// Defines globalThis.__vasco_codec = { pack, unpack }.
extern const char* const kWorkerCodec;

// A dedicated worker: a script running on its own thread with its own JavaScript engine. The
// page and the worker talk only through these two queues of packed messages.
struct WorkerThread {
    int id = 0;
    Url url;
    Url referer;
    std::string source;
    bool module = false;
    std::string name;

    std::mutex m;
    std::condition_variable wake;
    std::deque<std::string> inbox;
    // Each event is {kind, data}: kind is message, error or log.
    std::deque<std::pair<std::string, std::string>> outbox;
    std::atomic<bool> stop{false};
    std::atomic<bool> finished{false};

    void push_out(const std::string& kind, const std::string& data);
};

// Starts the worker's thread. The thread keeps the worker alive until it ends.
void start_worker(const std::shared_ptr<WorkerThread>& worker);
