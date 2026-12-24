#include "core/call_order_trace.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <format>
#include <string>
#include <utility>
#include <vector>

#include "core/guest_memory.h"
#include "core/log.h"

namespace tox2 {

namespace {

constexpr std::uint32_t kFrameMark = 0xffffffffu;
constexpr std::uint32_t kScriptArguments = 0xfffffffeu;
constexpr std::uint32_t kScriptRegister = 0xfffffffdu;

constexpr std::uint32_t kScriptCall = 0x003f4110u;          // r4 = argument count, r5 = the arguments, 8 bytes each
constexpr std::uint32_t kScriptPushRegister = 0x003e6378u;  // r3 = the script; pushes one of its registers

using Entry = std::array<std::uint32_t, 6>;

// Entries kept of one battle frame; one has about 50,000. After the last frame of a fight the same thread runs the
// field, which would go on filling that frame until the memory is gone.
constexpr std::size_t kMostEntries = 1'000'000;

const char* setting(const char* name) {
    const char* value = std::getenv(name);  // NOLINT(concurrency-mt-unsafe): only read, never set
    return value != nullptr && value[0] != '\0' ? value : nullptr;
}

struct CallOrder {
    std::FILE* file = nullptr;
    std::uint64_t first = 1;
    std::uint64_t last = 1000;
    std::vector<Entry> entries;           // of the battle frame that runs now
    std::size_t kept_frames = 0;          // 0: every frame is written at once
    std::deque<std::vector<Entry>> kept;  // the frames before it, oldest first
    std::atomic<bool> write_kept{false};
    int frames_to_follow = 2;
    std::string memory_stem;
    std::vector<std::uint64_t> memory_frames;
};

void readSettings(CallOrder& order) {
    if (const char* path = setting("TOX2_TRACE_CALL_ORDER")) {
        order.file = std::fopen(path, "wb");
        if (order.file == nullptr) logError("CALL ORDER: cannot open {}", path);
    }
    if (const char* frames = setting("TOX2_TRACE_CALL_FRAMES")) {
        char* end = nullptr;
        order.first = std::strtoul(frames, &end, 10);
        if (*end == '-') order.last = std::strtoul(end + 1, nullptr, 10);
    }
    if (const char* ring = setting("TOX2_TRACE_CALL_RING")) {
        order.kept_frames = std::strtoul(ring, nullptr, 10);
        order.last = ~0ull;
    }
    if (const char* stem = setting("TOX2_TRACE_MEMORY")) {
        order.memory_stem = stem;
        const char* frames = setting("TOX2_TRACE_MEMORY_FRAMES");
        for (const char* at = frames != nullptr ? frames : "1"; *at != '\0';) {
            char* end = nullptr;
            order.memory_frames.push_back(std::strtoul(at, &end, 10));
            if (end == at) break;
            at = *end == ',' ? end + 1 : end;
        }
    }
}

CallOrder& callOrder() {
    static CallOrder instance;
    [[maybe_unused]] static const bool read = (readSettings(instance), true);
    return instance;
}

// The fight's thread while a frame is being written; null otherwise.
std::atomic<const Tox2PpuContext*> g_traced{nullptr};

std::uint32_t wordAt(const std::uint8_t* base, std::uint32_t address) {
    if (!process().memory.isCommitted(address, 4)) return 0xdeadbeefu;
    return tox2Read32(base, address);
}

void writeMemory(const std::string& stem, std::uint64_t frame) {
    constexpr std::uint32_t kPage = 0x1000;
    const GuestMemory& memory = process().memory;
    std::FILE* out = std::fopen(std::format("{}{}.bin", stem, frame).c_str(), "wb");
    std::FILE* index = std::fopen(std::format("{}{}.idx", stem, frame).c_str(), "w");
    std::uint64_t offset = 0;
    if (out != nullptr && index != nullptr) {
        for (const GuestRegion& region : {kMainRegion, kUser1mRegion, kUser64kRegion, kStackRegion}) {
            for (std::uint32_t at = region.begin; at < region.end;) {
                const std::uint32_t begin = at;
                while (at < region.end && memory.isCommitted(at, kPage)) at += kPage;
                if (at == begin) {
                    at += kPage;
                    continue;
                }
                std::fwrite(memory.base() + begin, 1, at - begin, out);
                std::fputs(std::format("{:08x} {:x} {:x} {}\n", begin, offset, at - begin, region.name).c_str(), index);
                offset += at - begin;
            }
        }
    }
    if (out != nullptr) std::fclose(out);
    if (index != nullptr) std::fclose(index);
    logInfo("CALL ORDER: memory at battle frame {}: {} bytes", frame, offset);
}

void keepFrame(CallOrder& order, const Tox2PpuContext* ctx, std::uint64_t frame) {
    std::vector<Entry> next;
    if (!order.entries.empty()) {
        order.kept.push_back(std::move(order.entries));
        if (order.kept.size() > order.kept_frames) {
            next = std::move(order.kept.front());  // its memory serves the next frame
            next.clear();
            order.kept.pop_front();
        }
    }
    order.entries = std::move(next);
    if (order.write_kept.load() && order.frames_to_follow-- == 0) {
        for (const std::vector<Entry>& entries : order.kept) {
            std::fwrite(entries.data(), sizeof(entries[0]), entries.size(), order.file);
        }
        std::fclose(std::exchange(order.file, nullptr));
        g_traced.store(nullptr);
        logInfo("CALL ORDER: the {} battle frames before {} are written", order.kept.size(), frame);
        return;
    }
    order.entries.push_back({kFrameMark, static_cast<std::uint32_t>(frame)});
    g_traced.store(ctx);
}

}  // namespace

bool callOrderTraced() {
    static const bool traced = setting("TOX2_TRACE_CALL_ORDER") != nullptr;
    return traced;
}

void callOrderFrame(const Tox2PpuContext* ctx, std::uint64_t frame) {
    CallOrder& order = callOrder();
    if (std::ranges::find(order.memory_frames, frame) != order.memory_frames.end()) {
        writeMemory(order.memory_stem, frame);
    }
    if (order.file == nullptr) return;
    if (order.kept_frames != 0) {
        keepFrame(order, ctx, frame);
        return;
    }
    if (!order.entries.empty()) {
        std::fwrite(order.entries.data(), sizeof(order.entries[0]), order.entries.size(), order.file);
        order.entries.clear();
    }
    const bool wanted = frame >= order.first && frame <= order.last;
    if (wanted) order.entries.push_back({kFrameMark, static_cast<std::uint32_t>(frame)});
    if (g_traced.exchange(wanted ? ctx : nullptr) != nullptr && !wanted) {
        std::fflush(order.file);
        logInfo("CALL ORDER: written up to battle frame {}", frame - 1);
    }
}

void writeKeptCalls() {
    if (callOrderTraced()) callOrder().write_kept.store(true);
}

void callOrderEntry(const Tox2PpuContext* ctx, const std::uint8_t* base, std::uint32_t address) {
    if (ctx != g_traced.load(std::memory_order_relaxed)) return;
    const auto word = [ctx](int reg) { return static_cast<std::uint32_t>(ctx->gpr[reg]); };
    std::vector<Entry>& entries = callOrder().entries;
    if (entries.size() >= kMostEntries) return;
    std::uint64_t sum = 0;
    for (const int reg : {1, 2}) {
        sum = (sum ^ ctx->fpr[reg].u64) * 0x100000001b3ull;
        sum ^= sum >> 32;
    }
    entries.push_back({address, word(3), word(4), word(5), static_cast<std::uint32_t>(sum >> 32),
                       static_cast<std::uint32_t>(sum)});
    if (address == kScriptCall) {
        Entry arguments{kScriptArguments};
        for (std::uint32_t i = 0; i < 5 && i < word(4); ++i) arguments[i + 1] = wordAt(base, word(5) + 8 * i + 4);
        entries.push_back(arguments);
    } else if (address == kScriptPushRegister) {
        const std::uint32_t script = word(3);
        const std::uint32_t at = wordAt(base, script + 0x14);
        const std::uint32_t code = wordAt(base, at);
        const std::uint32_t reg = (code >> 28) == 1 ? 0 : (code >> 16) & 0xffu;
        const std::uint32_t slot = script + 0x38 + 8 * reg;
        entries.push_back({kScriptRegister, reg, wordAt(base, slot), wordAt(base, slot + 4), at, 0});
    }
}

}  // namespace tox2
