#include "core/fight_state.h"

#include <cstring>
#include <mutex>

namespace tox2 {
namespace {

struct Entry {
    void* value;
    std::size_t size;
    std::size_t at;  // where its bytes are in `start` and in every copy
    FightScope scope;
};

struct Registry {
    std::mutex mutex;  // values of different files can be made known by different threads
    std::vector<Entry> entries;
    std::vector<std::byte> start;
};

Registry& registry() {
    // Never destroyed: static variables of other files are in it.
    static Registry& instance = *new Registry;
    return instance;
}

template <class Wanted>
void putStartValues(Wanted wanted) {
    Registry& r = registry();
    const std::lock_guard lock(r.mutex);
    for (const Entry& entry : r.entries) {
        if (wanted(entry)) std::memcpy(entry.value, r.start.data() + entry.at, entry.size);
    }
}

}  // namespace

namespace detail {

void addFightValue(void* value, std::size_t size, FightScope scope) {
    Registry& r = registry();
    const std::lock_guard lock(r.mutex);
    r.entries.push_back({.value = value, .size = size, .at = r.start.size(), .scope = scope});
    r.start.resize(r.start.size() + size);
    std::memcpy(r.start.data() + r.entries.back().at, value, size);
}

}  // namespace detail

void resetBattleValues() {
    putStartValues([](const Entry& entry) { return entry.scope != FightScope::Kept; });
}

void resetFightValues() {
    putStartValues([](const Entry& entry) { return entry.scope == FightScope::Fight; });
}

void saveFightValues(std::vector<std::byte>& out) {
    Registry& r = registry();
    const std::lock_guard lock(r.mutex);
    out.resize(r.start.size());
    for (const Entry& entry : r.entries) std::memcpy(out.data() + entry.at, entry.value, entry.size);
}

void loadFightValues(const std::vector<std::byte>& in) {
    Registry& r = registry();
    const std::lock_guard lock(r.mutex);
    for (const Entry& entry : r.entries) {
        const std::vector<std::byte>& from = entry.at < in.size() ? in : r.start;
        std::memcpy(entry.value, from.data() + entry.at, entry.size);
    }
}

std::uint64_t hashFightValues() {
    Registry& r = registry();
    const std::lock_guard lock(r.mutex);
    std::uint64_t hash = 0xcbf29ce484222325ull;  // FNV-1a
    for (const Entry& entry : r.entries) {
        if (entry.scope == FightScope::Kept) continue;
        for (std::size_t i = 0; i < entry.size; ++i) {
            hash = (hash ^ std::to_integer<std::uint64_t>(static_cast<const std::byte*>(entry.value)[i])) *
                   0x100000001b3ull;
        }
    }
    return hash;
}

}  // namespace tox2
