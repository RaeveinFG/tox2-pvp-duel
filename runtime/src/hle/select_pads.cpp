#include "hle/select_pads.h"

#include <cstdint>

#include "hle/hle.h"
#include "hle/save_dialog_model.h"
#include "input/pad_buttons.h"

namespace tox2 {

namespace {

SelectSample sampleOf(const PadPortState& pad) {
    if (!pad.connected) return {};
    const DialogButtons buttons = dialogButtons();
    const PadSample state = padSampleFromState(pad);
    const auto held = [&state](PadButton button) { return (state.buttons & padButtonBit(button)) != 0; };
    const auto stick_x = static_cast<std::uint8_t>(pad.button[kPadButtonAnalogLeftX]);
    return {.up = held(PadButton::Up) || state.left_y < DialogInput::kStickLow,
            .down = held(PadButton::Down) || state.left_y > DialogInput::kStickHigh,
            .left = held(PadButton::Left) || stick_x < DialogInput::kStickLow,
            .right = held(PadButton::Right) || stick_x > DialogInput::kStickHigh,
            .accept = held(buttons.enter),
            .back = held(buttons.back),
            .l1 = held(PadButton::L1),
            .r1 = held(PadButton::R1)};
}

}  // namespace

std::array<SelectSample, 2> sampleSelectPads() { return {sampleOf(pollHostPad(0)), sampleOf(pollHostPad(1))}; }

SelectSample sampleOwnPad() { return sampleOf(pollPlayersPad()); }

}  // namespace tox2
