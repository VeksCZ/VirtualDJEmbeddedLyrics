#include "PendingJobs.hpp"

#include <cstdio>
#include <thread>

namespace fs = std::filesystem;
namespace {
int failures = 0;
void Check(bool ok, const char* what) {
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}
std::size_t Count(const fs::path& directory) {
    return static_cast<std::size_t>(std::distance(fs::directory_iterator(directory), fs::directory_iterator()));
}
std::string Read(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}
}  // namespace

int main() {
    const auto root = fs::temp_directory_path() /
        ("lrc-pending-" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count()));
    const auto store = root / "jobs";
    fs::create_directories(root);
    const fs::path a = root / fs::path(u8"Příliš žluťoučký.mp3"), b = root / "b.mp3";
    std::ofstream(a) << "x";
    std::ofstream(b) << "x";
    const auto dead = [](std::uint32_t) { return false; };
    const auto alive = [](std::uint32_t) { return true; };
    const auto same = [](const fs::path&) -> std::uint64_t { return 42; };
    const auto changed = [](const fs::path&) -> std::uint64_t { return 43; };

    const PendingJobs first(store, 100), second(store, 200), third(store, 300);
    Check(!first.Any(), "missing folder means no jobs");

    const auto old = first.Store(a, "timed", "old", 42);
    const auto newer = first.Store(a, "untimed", "new", 42);
    const auto other = first.Store(b, "recording", "0\tx", 42);
    Check(old && newer && other, "jobs stored");
    Check(!PendingJobs::Current(*old) && PendingJobs::Current(*newer), "newest edit of a track wins");
    Check(Count(store) == 4, "replaced job leaves no files");

    Check(first.Adopt(dead, same).empty(), "own jobs are not adopted");
    Check(second.Adopt(alive, same).empty(), "jobs of a running process are not adopted");
    const auto adopted = second.Adopt(dead, same);
    Check(adopted.size() == 2, "jobs of a dead process are adopted");
    Check(second.Adopt(dead, same).empty(), "adopted only once");
    for (const auto& job : adopted) {
        if (job.audio == a) Check(job.mode == "untimed" && Read(job.text) == "new", "content and path survive");
        if (job.audio == b) PendingJobs::Finish(job);
    }
    Check(Count(store) == 2, "finished job is removed");

    fs::rename(a, root / "away.mp3");
    Check(third.Adopt(dead, same).empty() && third.Any(), "job waits while its MP3 is missing");
    fs::rename(root / "away.mp3", a);
    Check(third.Adopt(dead, changed).empty() && Count(store) == 0, "lyrics changed elsewhere are not overwritten");

    first.Store(a, "timed", "x", 42);
    int attempts = 0;
    for (std::uint32_t process = 1000; process < 1020; ++process)
        attempts += static_cast<int>(PendingJobs(store, process).Adopt(dead, same).size());
    Check(attempts == 5 && Count(store) == 0, "gives up after several attempts");

    // LRC Master and LRC Deck start together: exactly one of them may get each job.
    int wrong = 0;
    for (std::uint32_t round = 0; round < 300; ++round) {
        first.Store(a, "timed", "x", 42);
        std::atomic<int> ready{0}, got{0};
        const auto adopt = [&] {
            const PendingJobs instance(store, 5000 + round);
            ++ready;
            while (ready < 2) std::this_thread::yield();
            got += static_cast<int>(instance.Adopt(dead, same).size());
        };
        std::thread other_instance(adopt);
        adopt();
        other_instance.join();
        if (got != 1) ++wrong;
    }
    if (wrong) std::printf("%d of 300 rounds wrong\n", wrong);
    Check(wrong == 0, "two instances never adopt the same job");
    first.Store(a, "timed", "x", 42);
    Check(second.Adopt(dead, changed).empty() && Count(store) == 0, "no claims are left behind");

    std::ofstream(store / "junk.job") << "nonsense";
    std::ofstream(store / "1-1.0.7.job") << "timed";
    Check(second.Adopt(dead, same).empty(), "damaged files are ignored");

    std::ofstream(root / "file") << "x";
    Check(!PendingJobs(root / "file" / "jobs", 1).Store(a, "timed", "x", 1), "unwritable folder is reported");

    fs::remove_all(root);
    if (!failures) std::printf("pending job tests passed\n");
    return failures ? 1 : 0;
}
