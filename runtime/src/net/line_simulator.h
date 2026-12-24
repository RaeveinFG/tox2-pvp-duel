#pragma once

// A made-up line between two PCs: every packet arrives late, some get lost, some arrive twice or out of order. Used by
// the tests, and by the game to try an online match on one PC as if the players were far apart.

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <string_view>
#include <utility>
#include <vector>

namespace tox2::net {

class LineSimulator {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    struct Settings {
        int delay_ms = 0;   // one way
        int jitter_ms = 0;  // up to this much more, drawn for each packet; also what changes their order
        int loss_percent = 0;
        int double_percent = 0;  // arrives twice
        int doze_ms = 0;         // up to this much more after a pause: a Wi-Fi radio that saves power has to wake up
        bool any() const {
            return delay_ms != 0 || jitter_ms != 0 || loss_percent != 0 || double_percent != 0 || doze_ms != 0;
        }
    };

    LineSimulator(const Settings& settings, std::uint32_t seed) : settings_(settings), random_(seed) {}

    void put(std::vector<std::uint8_t> packet, TimePoint now) {
        constexpr std::chrono::milliseconds kAwakeFor{50};
        dozing_ = settings_.doze_ms > 0 && last_put_ && now - *last_put_ > kAwakeFor;
        last_put_ = now;
        if (percent() < settings_.loss_percent) return;
        if (percent() < settings_.double_percent) queue(packet, now);
        queue(std::move(packet), now);
    }

    // The next packet that has arrived by now.
    std::optional<std::vector<std::uint8_t>> take(TimePoint now) {
        const auto first = on_the_way_.begin();
        if (first == on_the_way_.end() || first->first > now) return std::nullopt;
        std::vector<std::uint8_t> packet = std::move(first->second);
        on_the_way_.erase(first);
        return packet;
    }

private:
    int percent() { return static_cast<int>(random_() % 100u); }
    void queue(std::vector<std::uint8_t> packet, TimePoint now) {
        int extra = settings_.jitter_ms > 0 ? static_cast<int>(random_() % (settings_.jitter_ms + 1)) : 0;
        if (dozing_) extra += static_cast<int>(random_() % (settings_.doze_ms + 1));
        on_the_way_.emplace(now + std::chrono::milliseconds(settings_.delay_ms + extra), std::move(packet));
    }

    Settings settings_;
    std::mt19937 random_;
    std::optional<TimePoint> last_put_;
    bool dozing_ = false;
    std::multimap<TimePoint, std::vector<std::uint8_t>> on_the_way_;
};

// "delay=40,jitter=10,loss=5,double=1,doze=100"; nothing for a text that is not of this form.
std::optional<LineSimulator::Settings> parseLineSettings(std::string_view text);

}  // namespace tox2::net
