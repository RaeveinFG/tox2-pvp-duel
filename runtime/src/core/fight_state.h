#pragma once

// What the Versus rules remember from one battle frame to the next: timers, the last HP and TP, combos, who is hidden.
//
// The rules run inside the game's own frame and keep these values in static variables next to the code that uses them.
// A fight that has to run the same way on two PCs needs more than that: both have to start it with the same values, and
// a rollback has to take all of them back to an earlier frame. So such a variable is declared through one of the
// functions below, which makes it known here:
//
//   static auto& last_hp = tox2::fightValue<std::array<std::uint32_t, 4>>();
//
// Only the fight's thread touches the values and calls these functions.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace tox2 {

enum class FightScope {
    Fight,   // starts afresh with a new battle and again with its first counted frame: the frames before that, while
             // the battle fades in, are not the same number on two PCs
    Battle,  // starts afresh with a new battle: what is learned while the fighters appear
    Kept,    // never starts afresh: a value of the game's own that has to be put back later
};

namespace detail {

// Whether a value can be copied byte by byte. Other threads may look at a value in an atomic, such as the overlay at
// the score; only the fight's thread copies it.
template <class T>
inline constexpr bool kCopiesAsBytes = std::is_trivially_copyable_v<T>;
template <class T>
inline constexpr bool kCopiesAsBytes<std::atomic<T>> =
        std::atomic<T>::is_always_lock_free && sizeof(std::atomic<T>) == sizeof(T);
template <class T, std::size_t N>
inline constexpr bool kCopiesAsBytes<std::array<T, N>> = kCopiesAsBytes<T>;
template <class T, std::size_t N>
inline constexpr bool kCopiesAsBytes<T[N]> = kCopiesAsBytes<T>;

// Takes `size` bytes at `value` into the list, with their present content as the start value.
void addFightValue(void* value, std::size_t size, FightScope scope);

}  // namespace detail

// For a variable that exists already.
template <class T>
bool trackFightValue(T& value, FightScope scope) {
    static_assert(detail::kCopiesAsBytes<T>, "a rollback copies the values byte by byte");
    detail::addFightValue(&value, sizeof(T), scope);
    return true;
}

// Each call makes a new value, so the result belongs into a static reference.
template <class T>
T& makeFightValue(FightScope scope, const T& start) {
    T* const value = new T(start);  // lives as long as the program, like the static variable it stands for
    trackFightValue(*value, scope);
    return *value;
}
template <class T>
T& fightValue(const T& start = {}) {
    return makeFightValue<T>(FightScope::Fight, start);
}
template <class T>
T& battleValue(const T& start = {}) {
    return makeFightValue<T>(FightScope::Battle, start);
}
template <class T>
T& keptValue(const T& start = {}) {
    return makeFightValue<T>(FightScope::Kept, start);
}

// A new battle: everything but the kept values gets its start value.
void resetBattleValues();
// The first counted frame of a fight: the values of scope Fight get their start value.
void resetFightValues();

// Copies all values into `out`, which is resized as needed, or back. A value that did not exist yet when the copy was
// made gets its start value.
void saveFightValues(std::vector<std::byte>& out);
void loadFightValues(const std::vector<std::byte>& in);

// Of all values but the kept ones, to compare two runs. Only for research: a struct's padding is hashed too.
std::uint64_t hashFightValues();

}  // namespace tox2
