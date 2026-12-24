#include "core/voice_clock.h"

#include <algorithm>
#include <array>
#include <chrono>

#include "core/fight_state.h"
#include "core/log.h"
#include "core/threads.h"
#include "tox2/ppu.h"
#include "tox2/voice_clock.h"

namespace tox2 {
namespace {

constexpr std::uint32_t kFramesPerSecond = 60;
constexpr std::uint32_t kEndless = 0xffffffffu;

// The sound player: a pointer to {system, voice players}, the mixer's pointer, and the random generator's state.
constexpr std::uint32_t kSoundRoot = 0x010c8a88;
constexpr std::uint32_t kMixerPointer = 0x010c88dc;
constexpr std::uint32_t kRandomPointer = 0x010c8aa0;

// A voice slot (0x16c bytes): the sound's handle at +0, its state at +8.
constexpr std::uint32_t kSlots = 192;
constexpr std::uint32_t kSlotSize = 0x16c;
constexpr std::uint32_t kSlotFree = 0;
constexpr std::uint32_t kSlotStarted = 2;
constexpr std::uint32_t kSlotLocked = 6;

// The voice player of a slot (0x48 bytes): the mixer's voice at +4 or -1, whether it is paused at +0x1c.
constexpr std::uint32_t kPlayers = 0x24014;
constexpr std::uint32_t kPlayerSize = 0x48;

// A voice of the mixer (0x2f0 bytes): the format at +0x1b4, the sample rate at +0x1bc, whether it is paused at +0x1cc,
// its decoder at +0x2ec.
constexpr std::uint32_t kVoiceSize = 0x2f0;
constexpr std::uint32_t kFormatVag = 0x56414720;   // 'VAG '
constexpr std::uint32_t kFormatIs14 = 0x49533134;  // 'IS14'

// The stream players: a pointer to {count, addresses of the players}. A player has its state at +0x274 and the mixer's
// voice at +0x290 (or -1). Its thread fills in what the sound's header says: the sample rate at +0x15c, the length of
// the loop at +0x16c, the samples at +0x180. The sample to start at is at +0x148.
constexpr std::uint32_t kStreamsPointer = 0x010c8bac;
constexpr std::uint32_t kStreams = 8;
constexpr std::uint32_t kStreamFree = 0;
constexpr int kStreamPlays = 3;
constexpr int kStreamPaused = 4;
// A stream is heard some time after its start, because its thread has to read from the disk first. The fight counts
// this many battle frames for that, which is more than an SSD needs, so the sound is over when the fight says so.
constexpr std::uint32_t kStreamLead = 6;
// The same for a stop: the thread notices it a moment later.
constexpr std::uint32_t kStreamStopLead = 2;

struct VoiceTime {
    std::uint32_t handle;  // 0 = the slot is free
    std::uint32_t played;  // battle frames, without those spent paused
    std::uint32_t length;  // battle frames, kEndless for a loop, 0 = by the audio device
    bool stopped;
};

struct StreamTime {
    std::uint32_t player;   // its address, 0 = not used yet
    std::uint32_t started;  // g_updates at the start, moved on while the stream is paused
    std::uint32_t stop_by;  // g_updates at which a stop takes effect, kEndless without one
    bool plays;
};

// Only the fight's thread, which runs the sound player's update, touches these.
bool g_running = false;
std::uint32_t g_updates = 0;  // of the sound player since the start of the clock, one per battle frame
std::array<VoiceTime, kSlots> g_voices{};
std::array<StreamTime, kStreams> g_streams{};
// The clock sets them itself at the start of a fight.
[[maybe_unused]] const bool g_tracked =
        trackFightValue(g_running, FightScope::Kept) && trackFightValue(g_updates, FightScope::Kept) &&
        trackFightValue(g_voices, FightScope::Kept) && trackFightValue(g_streams, FightScope::Kept);

std::uint32_t mixerVoice(const std::uint8_t* base, std::uint32_t index) {
    return tox2Read32(base, tox2Read32(base, kMixerPointer) + 0xb0) + index * kVoiceSize;
}

std::uint32_t framesOf(std::uint32_t samples, std::uint32_t rate) {
    if (rate == 0) return 0;
    return static_cast<std::uint32_t>((std::uint64_t{samples} * kFramesPerSecond + rate - 1) / rate);
}

std::uint32_t firstPlayer(const std::uint8_t* base) {
    return tox2Read32(base, tox2Read32(base, kSoundRoot) + 4) + kPlayers;
}

// The battle frames the sound of voice player `player` lasts, from the sample count its decoder has read.
std::uint32_t soundFrames(const std::uint8_t* base, std::uint32_t player) {
    const std::uint32_t index = tox2Read32(base, player + 4);
    if (index == 0xffffffffu) return 0;
    const std::uint32_t voice = mixerVoice(base, index);
    const std::uint32_t decoder = tox2Read32(base, voice + 0x2ec);
    const std::uint32_t rate = tox2Read32(base, voice + 0x1bc);
    std::uint32_t samples = 0;
    std::uint8_t loops = 0;
    const std::uint32_t format = tox2Read32(base, voice + 0x1b4);
    if (format == kFormatVag) {
        samples = tox2Read32(base, decoder + 0xa0);
        loops = tox2Read8(base, decoder + 0xa4);
    } else if (format == kFormatIs14) {
        samples = tox2Read32(base, decoder + 0x3c);
        loops = tox2Read8(base, decoder + 0x50);
    } else {
        static bool logged = false;
        if (!logged) logWarn("VOICE CLOCK: sounds of format {:08x} still end by the audio device", format);
        logged = true;
        return 0;
    }
    return loops != 0 ? kEndless : framesOf(samples, rate);
}

StreamTime* findStream(std::uint32_t player) {
    const auto found = std::ranges::find(g_streams, player, &StreamTime::player);
    return found != g_streams.end() ? &*found : nullptr;
}

void startStream(std::uint32_t player) {
    StreamTime* stream = findStream(player);
    if (stream == nullptr) stream = findStream(0);
    if (stream == nullptr) return;
    *stream = {.player = player, .started = g_updates, .stop_by = kEndless, .plays = true};
}

std::uint32_t streamState(const std::uint8_t* base, std::uint32_t player) { return tox2Read32(base, player + 0x274); }

bool streamPaused(const std::uint8_t* base, std::uint32_t player) {
    const std::uint32_t index = tox2Read32(base, player + 0x290);
    if (streamState(base, player) == kStreamFree || index == 0xffffffffu) return false;
    return tox2Read32(base, mixerVoice(base, index) + 0x1cc) != 0;
}

// Lets the stream player's thread work until `ready` holds.
template <class Ready>
void waitForStream(const char* what, Ready ready) {
    constexpr std::chrono::microseconds kLookAgain{500};
    constexpr std::chrono::seconds kGiveUpAfter{5};
    const auto start = std::chrono::steady_clock::now();
    while (!ready()) {
        if (std::chrono::steady_clock::now() - start > kGiveUpAfter) {
            logWarn("VOICE CLOCK: gave up waiting for {}", what);
            return;
        }
        sleepGuestThread(kLookAgain, what);
    }
}

// The length is known once the thread has read the header. A player that is free has read it or could not open the
// file.
void waitForStreamHeader(const std::uint8_t* base, std::uint32_t player) {
    waitForStream("a stream's header", [=] {
        const std::uint32_t state = streamState(base, player);
        return state == kStreamPlays || state == kStreamFree;
    });
}

// The battle frames the sound of `player` lasts; call waitForStreamHeader first.
std::uint32_t streamFrames(const std::uint8_t* base, std::uint32_t player) {
    if (tox2Read32(base, player + 0x16c) != 0) return kEndless;
    const std::uint32_t samples = tox2Read32(base, player + 0x180);
    const std::uint32_t first = std::min(tox2Read32(base, player + 0x148), samples);
    return framesOf(samples - first, tox2Read32(base, player + 0x15c));
}

// `frames` after `update`, where kEndless stays kEndless.
std::uint32_t updateAfter(std::uint32_t update, std::uint32_t frames) {
    return frames >= kEndless - update ? kEndless : update + frames;
}

void countUpdate(const std::uint8_t* base) {
    ++g_updates;
    for (StreamTime& stream : g_streams) {
        if (!stream.plays || !streamPaused(base, stream.player)) continue;
        ++stream.started;
        stream.stop_by = updateAfter(stream.stop_by, 1);
    }
}

// Speech and music that already play when the fight starts count from there.
void takeRunningStreams(const std::uint8_t* base) {
    const std::uint32_t table = tox2Read32(base, kStreamsPointer);
    const std::uint32_t count = std::min(tox2Read32(base, table), kStreams);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t player = tox2Read32(base, table + 4 + 4 * i);
        if (streamState(base, player) != kStreamFree) startStream(player);
    }
}

}  // namespace

void voiceClockFrame(std::uint8_t* base, std::uint32_t battle_frame) {
    if (!g_running || battle_frame <= 1) {
        g_voices.fill({});
        g_streams.fill({});
        g_updates = 0;
        g_running = true;
        takeRunningStreams(base);
    }
    tox2Write32(base, tox2Read32(base, kRandomPointer), battle_frame * 0x9e3779b1u);
}

void stopVoiceClock() { g_running = false; }

}  // namespace tox2

int tox2VoiceState(const std::uint8_t* base, std::uint32_t slots, std::uint32_t slot) {
    using namespace tox2;
    if (!g_running || slot >= kSlots) return kTox2VoiceByDevice;
    if (slot == 0) countUpdate(base);
    const std::uint32_t address = slots + slot * kSlotSize;
    const std::uint32_t handle = tox2Read32(base, address);
    const std::uint32_t state = tox2Read32(base, address + 8);
    VoiceTime& voice = g_voices[slot];
    if (state == kSlotFree || state == kSlotLocked) {
        voice.handle = 0;
        return kTox2VoiceByDevice;
    }
    const std::uint32_t player = firstPlayer(base) + slot * kPlayerSize;
    if (voice.handle != handle || state == kSlotStarted) {
        voice = {.handle = handle, .played = 0, .length = soundFrames(base, player), .stopped = false};
    } else if (tox2Read32(base, player + 0x1c) == 0) {
        voice.played++;
    }
    if (voice.length == 0) return kTox2VoiceByDevice;
    if (!voice.stopped && voice.played < voice.length) return kTox2VoicePlays;
    voice.handle = 0;
    return kTox2VoiceEnded;
}

void tox2VoiceStopped(const std::uint8_t* base, std::uint32_t player) {
    using namespace tox2;
    if (!g_running) return;
    const std::uint32_t slot = (player - firstPlayer(base)) / kPlayerSize;
    if (slot < kSlots) g_voices[slot].stopped = true;
}

int tox2StreamState(const std::uint8_t* base, std::uint32_t player, int state) {
    using namespace tox2;
    if (!g_running || state == kStreamPaused) return state;
    StreamTime* stream = findStream(player);
    if (stream == nullptr || !stream->plays) return state;
    const std::uint32_t heard = stream->started + kStreamLead;
    if (g_updates < std::min(heard, stream->stop_by)) return kStreamPlays;
    // From here on the answer depends on the length, which is the same everywhere, unlike the moment it gets known.
    waitForStreamHeader(base, player);
    if (g_updates < std::min(updateAfter(heard, streamFrames(base, player)), stream->stop_by)) return kStreamPlays;
    stream->plays = false;
    return streamState(base, player) == kStreamFree ? 0 : kTox2StreamLate;
}

void tox2StreamWait(const std::uint8_t* base, std::uint32_t player) {
    tox2::waitForStream("a stream's end", [=] { return tox2::streamState(base, player) == tox2::kStreamFree; });
}

void tox2StreamStarted(std::uint32_t player) {
    if (tox2::g_running) tox2::startStream(player);
}

void tox2StreamStopped(const std::uint8_t* base, std::uint32_t player, std::int32_t fade_ms) {
    using namespace tox2;
    if (!g_running) return;
    StreamTime* stream = findStream(player);
    if (stream == nullptr || !stream->plays) return;
    const auto fade = static_cast<std::uint32_t>(std::max(fade_ms, 0));
    const std::uint32_t stop_by = updateAfter(g_updates, framesOf(fade, 1000) + kStreamStopLead);
    // A stopped thread does not read the header any more, but the sound may end before the stop takes effect.
    if (stop_by > stream->started + kStreamLead) waitForStreamHeader(base, player);
    stream->stop_by = std::min(stream->stop_by, stop_by);
}
