#include "net/line_simulator.h"

#include <charconv>

namespace tox2::net {

std::optional<LineSimulator::Settings> parseLineSettings(std::string_view text) {
    LineSimulator::Settings settings;
    while (!text.empty()) {
        const std::size_t comma = text.find(',');
        const std::string_view part = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        const std::size_t equals = part.find('=');
        if (equals == std::string_view::npos) return std::nullopt;
        const std::string_view name = part.substr(0, equals);
        const std::string_view number = part.substr(equals + 1);
        int value = 0;
        const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), value);
        if (error != std::errc{} || end != number.data() + number.size() || value < 0 || value > 5000) {
            return std::nullopt;
        }
        if (name == "delay") {
            settings.delay_ms = value;
        } else if (name == "jitter") {
            settings.jitter_ms = value;
        } else if (name == "loss") {
            settings.loss_percent = value;
        } else if (name == "double") {
            settings.double_percent = value;
        } else if (name == "doze") {
            settings.doze_ms = value;
        } else {
            return std::nullopt;
        }
    }
    return settings;
}

}  // namespace tox2::net
