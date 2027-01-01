#pragma once

#include "SharedLine.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

// Lyrics waiting to be written into an MP3 that VirtualDJ still holds open, kept on disk so that
// closing VirtualDJ doesn't lose them: the next start adopts and finishes them.
//
//   <track key>-<stamp>.txt                  what the tag writer reads
//   <track key>-<stamp>.<attempt>.<pid>.job  mode, fingerprint of the lyrics being replaced, MP3
//
// The process id names the owner. Only one plugin instance can adopt a job, see Adopt.
class PendingJobs {
public:
    struct Job {
        std::string mode;
        std::filesystem::path audio, text, file;
    };

    PendingJobs(std::filesystem::path directory, std::uint32_t process)
        : directory_(std::move(directory)), process_(process) {}

    // Replaces any older job for the same MP3. Empty when the folder can't be written.
    std::optional<Job> Store(const std::filesystem::path& audio, const std::string& mode,
                             const std::string& content, std::uint64_t fingerprint) const {
        static std::atomic<unsigned> counter{};
        std::error_code error;
        std::filesystem::create_directories(directory_, error);
        const auto key = std::to_string(SharedLineTable::Key(audio));
        const auto id = key + "-" +
            std::to_string(std::chrono::system_clock::now().time_since_epoch().count()) + "_" +
            std::to_string(++counter);
        Job job{mode, audio, directory_ / (id + ".txt"), directory_ / (Name(id, 0) + ".job")};
        const auto partial = directory_ / (id + ".part");
        const auto utf8 = audio.u8string();
        const bool written = Write(job.text, content) &&
            Write(partial, mode + "\n" + std::to_string(fingerprint) + "\n" +
                           std::string(utf8.begin(), utf8.end()) + "\n");
        if (written) std::filesystem::rename(partial, job.file, error);
        if (!written || error) {
            Remove(partial);
            Remove(job.text);
            return std::nullopt;
        }
        for (const auto& other : Files())
            if (other != job.file && other.filename().string().starts_with(key + "-")) Discard(other);
        return job;
    }

    // False once a newer edit of the same MP3 (possibly in another plugin) replaced the job.
    static bool Current(const Job& job) {
        std::error_code error;
        return job.file.empty() || std::filesystem::exists(job.file, error);
    }

    static void Finish(const Job& job) {
        Remove(job.file);
        Remove(job.text);
    }

    [[nodiscard]] bool Any() const { return !Files().empty(); }

    // Takes over jobs of processes that are gone. A job is dropped when the MP3's lyrics are no
    // longer the ones it was meant to replace (already written, or edited elsewhere since) or
    // after several failed attempts; it stays for later while the MP3 can't be found.
    template <class Running, class Fingerprint>
    std::vector<Job> Adopt(Running running, Fingerprint fingerprint) const {
        std::vector<Job> adopted;
        for (const auto& file : Files()) {
            const auto name = file.stem().string();   // <id>.<attempt>.<pid>
            const auto last = name.rfind('.');
            const auto middle = last == std::string::npos ? last : name.rfind('.', last - 1);
            if (middle == std::string::npos) continue;
            const auto owner = Number(name.substr(last + 1));
            const auto attempt = Number(name.substr(middle + 1, last - middle - 1));
            if (!owner || !attempt || *owner == process_ ||
                running(static_cast<std::uint32_t>(*owner))) continue;
            const auto id = name.substr(0, middle);
            std::error_code error;
            const Claim claim(directory_ / (id + ".claim." + std::to_string(process_)));
            if (!claim.held || !std::filesystem::exists(file, error)) continue;
            Job job;
            std::string expected, path;
            {
                std::ifstream input(file, std::ios::binary);
                std::getline(input, job.mode);
                std::getline(input, expected);
                std::getline(input, path);
            }
            const auto lyrics = Number(expected);
            if (!lyrics || path.empty() || *attempt >= kMaximumAttempts) { Discard(file); continue; }
            job.audio = std::filesystem::path(std::u8string(path.begin(), path.end()));
            if (!std::filesystem::exists(job.audio, error)) continue;
            if (fingerprint(job.audio) != *lyrics) { Discard(file); continue; }
            job.text = directory_ / (id + ".txt");
            job.file = directory_ / (Name(id, *attempt + 1) + ".job");
            std::filesystem::rename(file, job.file, error);
            if (!error) adopted.push_back(std::move(job));
        }
        return adopted;
    }

private:
    static constexpr std::uint64_t kMaximumAttempts = 5;

    // Renaming is no lock: on Windows two simultaneous renames of one file can both succeed.
    // Creating a directory succeeds for exactly one of them.
    struct Claim {
        explicit Claim(std::filesystem::path path) : directory(std::move(path)) {
            std::error_code error;
            held = std::filesystem::create_directory(directory, error) && !error;
        }
        ~Claim() { if (held) Remove(directory); }
        Claim(const Claim&) = delete;
        Claim& operator=(const Claim&) = delete;
        std::filesystem::path directory;
        bool held{};
    };

    std::string Name(const std::string& id, std::uint64_t attempt) const {
        return id + "." + std::to_string(attempt) + "." + std::to_string(process_);
    }
    static std::optional<std::uint64_t> Number(const std::string& text) {
        if (text.empty() || text.size() > 20) return std::nullopt;
        std::uint64_t value = 0;
        for (const char digit : text) {
            if (digit < '0' || digit > '9') return std::nullopt;
            value = value * 10 + static_cast<std::uint64_t>(digit - '0');
        }
        return value;
    }
    static bool Write(const std::filesystem::path& path, const std::string& content) {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << content;
        output.close();
        return !output.fail();
    }
    static void Remove(const std::filesystem::path& path) {
        std::error_code error;
        if (!path.empty()) std::filesystem::remove(path, error);
    }
    static void Discard(const std::filesystem::path& file) {
        const auto name = file.filename().string();
        Remove(file);
        Remove(file.parent_path() / (name.substr(0, name.find('.')) + ".txt"));
    }
    std::vector<std::filesystem::path> Files() const {
        std::vector<std::filesystem::path> files;
        std::error_code error;
        for (std::filesystem::directory_iterator it(directory_, error), end; !error && it != end; it.increment(error))
            if (it->path().extension() == ".job") files.push_back(it->path());
        return files;
    }

    std::filesystem::path directory_;
    std::uint32_t process_;
};
