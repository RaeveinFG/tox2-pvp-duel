#pragma once

// Research: writes the order in which the fight's thread enters the game's functions, and pictures of the guest's
// memory, to find where two copies of the same fight first differ.
//
//   TOX2_TRACE_CALL_ORDER=FILE          writes the entries there (about 1.5 MB per battle frame)
//   TOX2_TRACE_CALL_FRAMES=FIRST-LAST   the battle frames to write; 1-1000 when unset
//   TOX2_TRACE_CALL_RING=N              keeps the last N battle frames in memory instead, and writes them once
//                                       writeKeptCalls() asks for it, together with the two frames that follow
//   TOX2_TRACE_MEMORY=STEM              writes the memory at chosen battle frames to STEM<frame>.bin and .idx
//   TOX2_TRACE_MEMORY_FRAMES=N,N,...    which battle frames; 1 when unset (about 195 MB each)
//
// The entry file is a row of records of six 32-bit words: a function's address, r3, r4, r5, and a checksum of its first
// two floating-point arguments in two words. Other first words: 0xffffffff starts a battle frame (its number is the
// second word), 0xfffffffe holds the first five argument words of the script function that is called next, and
// 0xfffffffd the value a script is about to read from one of its registers.

#include <cstdint>

#include "tox2/ppu_context.h"

namespace tox2 {

// Whether the environment asks for the entries.
bool callOrderTraced();

// The fight, which runs on the thread of `ctx`, reached battle frame `frame`.
void callOrderFrame(const Tox2PpuContext* ctx, std::uint64_t frame);

// Two copies of the fight differ: writes the kept frames (TOX2_TRACE_CALL_RING). Only the first call counts.
void writeKeptCalls();

// A thread entered the function at `address`.
void callOrderEntry(const Tox2PpuContext* ctx, const std::uint8_t* base, std::uint32_t address);

}  // namespace tox2
