#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

// Current line of plain (untimed) lyrics per track, shared by every plugin instance in the
// process (LRC Master, LRC Deck): Next/Previous pressed on an instance that isn't drawing must
// still move the lyrics on screen. "Not stored" and "line 0" are the same thing.
//
// Lives in zero-initialised shared memory and is used from VirtualDJ's UI thread and its render
// thread at once. Each slot is one lock-free 64-bit value (48-bit track key, 16-bit line), so a
// reader can never see one track's key with another track's line.
class SharedLineTable {
public:
    static std::uint64_t Key(const std::filesystem::path& path) noexcept {
        std::uint64_t hash = 14695981039346656037ull;   // FNV-1a
        for (const auto unit : path.native()) {
            hash ^= static_cast<std::uint64_t>(unit);
            hash *= 1099511628211ull;
        }
        hash = (hash ^ (hash >> 48)) & kKeyMask;
        return hash ? hash : 1;
    }

    std::size_t Get(std::uint64_t key) const noexcept {
        for (const auto& slot : slots_) {
            const auto value = slot.load();
            if (value && (value >> 16) == key) return static_cast<std::size_t>(value & 0xFFFF);
        }
        return 0;
    }

    void Set(std::uint64_t key, std::size_t line) noexcept {
        const std::uint64_t value = line ? (key << 16) | (line < 0xFFFF ? line : 0xFFFF) : 0;
        for (auto& slot : slots_) {
            auto current = slot.load();
            while (current && (current >> 16) == key)
                if (slot.compare_exchange_weak(current, value)) return;
        }
        if (!value) return;
        for (auto& slot : slots_) {
            std::uint64_t empty = 0;
            if (slot.compare_exchange_strong(empty, value)) return;
        }
        // Full only if more tracks are in use than VirtualDJ has decks; drop an arbitrary one.
        slots_[key % slots_.size()].store(value);
    }

    // Forget tracks that are no longer loaded, so loading one again starts at its first line.
    void Retain(const std::vector<std::uint64_t>& keys) noexcept {
        for (auto& slot : slots_) {
            auto current = slot.load();
            if (!current) continue;
            bool keep = false;
            for (const auto key : keys) keep = keep || key == (current >> 16);
            if (!keep) slot.compare_exchange_strong(current, 0);
        }
    }

private:
    static constexpr std::uint64_t kKeyMask = (1ull << 48) - 1;
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    std::array<std::atomic<std::uint64_t>, 32> slots_{};
};
