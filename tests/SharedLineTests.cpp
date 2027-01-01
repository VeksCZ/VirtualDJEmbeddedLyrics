#include "SharedLine.hpp"

#include <cstdio>
#include <memory>
#include <string>
#include <thread>

namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}
}  // namespace

int main() {
    const auto a = SharedLineTable::Key("music/a.mp3"), b = SharedLineTable::Key("music/b.mp3");
    Check(a != b, "different tracks have different keys");
    Check(a == SharedLineTable::Key("music/a.mp3"), "key is stable");

    auto table = std::make_unique<SharedLineTable>();
    Check(table->Get(a) == 0, "unknown track starts at the first line");
    table->Set(a, 5);
    table->Set(b, 9);
    Check(table->Get(a) == 5 && table->Get(b) == 9, "tracks keep separate lines");
    table->Set(a, 4);
    Check(table->Get(a) == 4, "line can go back");
    table->Set(a, 0);
    Check(table->Get(a) == 0 && table->Get(b) == 9, "back to the first line");
    table->Set(a, 70000);
    Check(table->Get(a) == 0xFFFF && table->Get(b) == 9, "huge line is clamped, key intact");

    table->Retain({b});
    Check(table->Get(a) == 0 && table->Get(b) == 9, "unloaded track is forgotten");

    for (int i = 0; i < 100; ++i) table->Set(SharedLineTable::Key(std::to_string(i)), 7);
    Check(table->Get(SharedLineTable::Key("99")) == 7, "a full table still accepts a new track");

    // Two threads on different tracks: neither may ever read the other's line.
    table->Retain({});
    bool mixed = false;
    auto work = [&](std::uint64_t key, std::size_t base, bool& bad) {
        for (std::size_t i = 0; i < 200000; ++i) {
            table->Set(key, base + i % 100);
            if (table->Get(key) != base + i % 100) bad = true;
        }
    };
    bool mixedB = false;
    std::thread other([&] { work(b, 1000, mixedB); });
    work(a, 1, mixed);
    other.join();
    Check(!mixed && !mixedB, "concurrent tracks do not mix");

    if (!failures) std::printf("shared line tests passed\n");
    return failures ? 1 : 0;
}
