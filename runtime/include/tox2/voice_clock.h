#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Sounds of an online fight. The fight's scripts ask the game's sound player whether a sound still plays: an attack
// object, for example, stays until its own sound is over. The answer comes from the audio device's thread, and for
// speech also from the thread that reads it from the disk, so two copies of the game can get it a battle frame apart,
// and their scripts take different paths from there on. While the voice clock runs, a sound lasts the number of battle
// frames that follows from its own length instead. What is heard does not change.
//
// Sound effects: the sound player has 192 voice slots. Once per battle frame its update fn_0095ff00 calls fn_0096748c
// for each of them, which frees the slot when the device is done.
// Speech and music: 8 stream players, each with a thread of its own. The fight asks for their state (+0x274) through
// fn_00980b40 and fn_0097e758, also to find a free one for the next line.
//
// The wrappers in runtime/src/ppu_overrides/voice_clock.c ask here.

enum {
    kTox2VoiceByDevice,  // the clock is off or does not know the sound: the audio device decides
    kTox2VoicePlays,
    kTox2VoiceEnded,
};

// The state of voice slot `slot` in the slot table at `slots`. Call it once per slot and update: it counts the frames.
int tox2VoiceState(const uint8_t* base, uint32_t slots, uint32_t slot);

// The sound player stops the voice at `player` (fn_0096b144), for example at the end of a fade-out.
void tox2VoiceStopped(const uint8_t* base, uint32_t player);

enum {
    // Returned by tox2StreamState when the stream should be over by now but its own thread is late: the caller stops
    // the stream player and calls tox2StreamWait.
    kTox2StreamLate = -1,
};

// The state the fight sees of the stream player at `stream`, which itself reports `state` (0 = free).
int tox2StreamState(const uint8_t* base, uint32_t stream, int state);

// Waits until the stopped stream player at `stream` is free.
void tox2StreamWait(const uint8_t* base, uint32_t stream);

// The fight has started the stream player at `stream`, or is about to stop it with a fade of `fade_ms` milliseconds.
void tox2StreamStarted(uint32_t stream);
void tox2StreamStopped(const uint8_t* base, uint32_t stream, int32_t fade_ms);

#ifdef __cplusplus
}
#endif
