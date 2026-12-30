#include "core/poll_loop.h"
#include "core/session_journal.h"
#include "ext/json.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
int checks = 0, failures = 0;
void check(bool value, const char* description) {
    ++checks;
    if (!value) { ++failures; std::printf("FAIL %s\n", description); }
}
void journal_tests(const std::string& path) {
    std::filesystem::remove(path);
    SessionJournal journal(path);
    std::string value;
    check(!journal.recover(value), "missing journal");
    check(journal.append("first"), "append first");
    check(journal.append("second"), "append second");
    check(journal.recover(value) && value == "second", "recover latest");
    { std::ofstream out(path, std::ios::binary | std::ios::app); out << "torn"; }
    check(journal.recover(value) && value == "second", "ignore incomplete tail");
    check(journal.append("third"), "repair tail and append");
    check(journal.recover(value) && value == "third", "recover repaired journal");
    auto size = std::filesystem::file_size(path);
    std::filesystem::resize_file(path, size - 1);
    check(journal.recover(value) && value == "second", "ignore truncated payload");
    check(!journal.append(std::string(1024 * 1024 + 1, 'x')), "reject oversized record");
    std::filesystem::remove(path);
    std::filesystem::remove(path + ".lock");
}
void loop_tests() {
    PollLoop loop;
    bool ready = false;
    int calls = 0;
    auto id = loop.watch([&] { return ready ? PollLoop::State::Ready : PollLoop::State::Pending; },
                         [&] { ++calls; loop.watch([] { return PollLoop::State::Ready; }, [&] { ++calls; }); });
    loop.poll();
    check(calls == 0, "pending task not invoked");
    ready = true;
    loop.poll();
    check(calls == 1, "ready task invoked once");
    loop.poll();
    check(calls == 2 && loop.empty(), "callback-added task runs next poll");
    loop.cancel(id);
    auto cancelled = loop.watch([] { return PollLoop::State::Ready; }, [&] { ++calls; });
    loop.cancel(cancelled);
    loop.watch([] { return PollLoop::State::Cancelled; }, [&] { ++calls; });
    loop.poll();
    check(calls == 2 && loop.empty(), "cancelled tasks do not run");
}
void parser_tests() {
    Json value;
    std::string err;
    check(parse_json("/* config */ {\"a\":[true,{\"b\":2}]} ", value, err), "nested config");
    auto a = value.get("a");
    check(a && a->is_array() && a->items.size() == 2, "array values");
    check(!parse_json("{\"a\": [}", value, err), "mismatched delimiters");
    check(!parse_json("true garbage", value, err), "trailing input");
    check(parse_json("\"hello\\nworld\"", value, err) && value.text == "hello\nworld", "escaped string");
}
}
int main(int argc, char** argv) {
    journal_tests(argc > 1 ? argv[1] : "engine-test.wal");
    loop_tests();
    parser_tests();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
