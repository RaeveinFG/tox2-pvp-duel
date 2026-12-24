#pragma once

#include <cstdint>

namespace tox2 {

// Starts the voice clock (tox2/voice_clock.h) at the first battle frame of a fight and gives the sound player's random
// numbers, which pick between variants of a sound of different length, a start value that depends on the frame only.
// Called by the fight's thread at every battle frame.
void voiceClockFrame(std::uint8_t* base, std::uint32_t battle_frame);

// Gives the decision back to the audio device.
void stopVoiceClock();

}  // namespace tox2
