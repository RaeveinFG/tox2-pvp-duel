// The training part of the overlay: the settings page (training_page.h) and the line about the session. Offline a
// change takes effect on the spot; two players who train together send it to each other (core/online_fight.h).
// Everything here runs on the renderer's thread.

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "core/guest_dump.h"
#include "core/log.h"
#include "core/match_rounds.h"
#include "core/online_fight.h"
#include "core/threads.h"
#include "core/training_frames.h"
#include "core/training_options.h"
#include "hle/hle.h"
#include "hle/select_pads.h"
#include "input/pad_buttons.h"
#include "overlay/debug_overlay.h"
#include "overlay/local_vs_screen.h"
#include "overlay/overlay_panels.h"
#include "overlay/training_panels.h"

namespace tox2 {

namespace {

using namespace std::chrono_literals;

constexpr float kLineSize = 19.0f;

// One line of text on a plate, centred at height `y` of a 900-unit screen.
void drawPlate(std::string_view text, float y, ImU32 color, ImU32 background, float text_size = kLineSize) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float u = viewport->Size.y / 900.0f;
    ImFont* font = ImGui::GetFont();
    const float size = text_size * u;
    const char* end = text.data() + text.size();
    const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.data(), end);
    const ImVec2 at(viewport->Pos.x + (viewport->Size.x - extent.x) * 0.5f, viewport->Pos.y + y * u - extent.y * 0.5f);
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const float pad = 10.0f * u;
    draw->AddRectFilled(ImVec2(at.x - pad, at.y - pad * 0.5f),
                        ImVec2(at.x + extent.x + pad, at.y + extent.y + pad * 0.5f), background, 8.0f * u);
    draw->AddText(font, size, at, color, text.data(), end);
}

// Under the top bar's round emblem, where the score pips are in Local VS (training has none). Gold for a moment after
// a change.
void drawTrainingLine(std::string_view text, bool lit) {
    drawPlate(text, 150.0f, lit ? IM_COL32(0xfd, 0xe6, 0x8a, 0xff) : IM_COL32(0xe0, 0xf2, 0xfe, 0xff),
              IM_COL32(11, 5, 29, 190));
}

// Who controls the opponent, and for the dummy its stance, guard and air tech when not the defaults.
std::string opponentText(TrainingBehaviour behaviour) {
    std::string text(trainingBehaviourName(behaviour));
    if (behaviour != TrainingBehaviour::Stand) return text;
    if (trainingStance() == kTrainingStanceJump) text += " \xc2\xb7 Jump";
    if (trainingGuard() == kTrainingGuardAlways) text += " \xc2\xb7 Guard";
    if (trainingGuard() == kTrainingGuardAfterHit) text += " \xc2\xb7 Guard after hit";
    if (trainingGuard() == kTrainingGuardRandom) text += " \xc2\xb7 Random guard";
    if (trainingDodge() == kTrainingDodgeAfterHit) text += " \xc2\xb7 Dodge after hit";
    if (trainingDodge() == kTrainingDodgeAfterGuard) text += " \xc2\xb7 Dodge after guard";
    if (trainingAirTech()) text += " \xc2\xb7 Air Tech";
    if (trainingDummyRules().playback != DummyRules::Playback::Off) text += " \xc2\xb7 Recorded moves";
    return text;
}

std::string takeText(const DummyTake& take) {
    if (take.frames == 0) {
        return std::format("Slot {}: you move the dummy. Recording starts with your first move.", take.slot + 1);
    }
    return std::format("Recording slot {}: {:.1f} s   \xc2\xb7   Select: done", take.slot + 1,
                       static_cast<double>(take.frames) / 60.0);
}

}  // namespace

void DebugOverlay::updateTrainingPage() {
    const bool asked = takeTrainingMenuRequest();
    const MatchPhase phase = matchView().phase;
    const bool can_open =
            versus_duel_ && pvpTraining() && pvpInBattle() && phase != MatchPhase::Off && phase != MatchPhase::Leaving;
    if (updateQuestionInFight(asked, can_open)) return;
    if (training_page_ && (asked || !can_open)) {
        // A second hold closes the page too, and so does the end of the duel under it.
        closeTrainingPage();
        return;
    }
    if (!training_page_) {
        if (!asked || !can_open) return;
        const TrainingCompany company = pvpTrainingTogether() ? TrainingCompany::Together
                                        : online_waiting_     ? TrainingCompany::AloneOnline
                                                              : TrainingCompany::Alone;
        training_page_.emplace(company, pvpTrainingBehaviour(), training_page_place_);
        setPadHeldByOverlay(true);  // the player's fighter stands still while the page is up
        logInfo("TRAINING: settings page open (Select held)");
    }
    const std::array<SelectSample, 2> samples =
            training_page_->together() ? std::array<SelectSample, 2>{sampleOwnPad()} : sampleSelectPads();
    const auto now = SelectInput::Clock::now();
    for (std::size_t pad = 0; pad < samples.size(); ++pad) {
        for (const TrainingPageRequest& request : training_page_->update(pad, samples[pad], now)) {
            doTrainingRequest(request);
            if (!training_page_) return;
        }
    }
    const DialogButtons buttons = dialogButtons();
    drawTrainingPage(*training_page_, padButtonName(buttons.enter), padButtonName(buttons.back), local_vs_fonts_);
}

bool DebugOverlay::updateQuestionInFight(bool asked, bool can_open) {
    if (local_vs_) return false;  // the select shows a question by itself
    const bool was_open = online_question_open_;
    if (!was_open) {
        // A player who reads the settings has stopped fighting already, so the question takes their place at once.
        const bool opens = can_open && (asked || training_page_);
        if (!opens || !online_waiting_ || !online_menu_ || !online_menu_->question()) return false;
        if (training_page_) closeTrainingPage();
        setPadHeldByOverlay(true);
    }
    const bool shown = updateQuestionPage(can_open && !(was_open && asked));
    if (!online_question_open_) setPadHeldByOverlay(false);
    return shown || asked;
}

void DebugOverlay::closeTrainingPage() {
    training_page_place_ = training_page_->place();
    const std::uint32_t control = training_page_->control();
    const bool together = training_page_->together();
    training_page_.reset();
    setPadHeldByOverlay(false);
    if (!together && pvpTraining()) setPvpTrainingBehaviour(control);
    logInfo("TRAINING: settings page closed");
}

void DebugOverlay::doTrainingRequest(const TrainingPageRequest& request) {
    using Kind = TrainingPageRequest::Kind;
    const bool together = training_page_->together();
    switch (request.kind) {
        case Kind::Step:
            if (together && isShared(request.option)) {
                sendTrainingCommand({.kind = TrainingCommand::Kind::Step, .option = request.option, .up = request.up});
                break;
            }
            stepTrainingChoice(request.option, request.up);
            logInfo("TRAINING: {}: {}", trainingOptionName(request.option), trainingChoiceText(request.option));
            break;
        case Kind::Record: {
            const int slot = trainingRecordSlot();
            closeTrainingPage();
            recordDummy(slot);
            logInfo("TRAINING: recording slot {}", slot + 1);
            break;
        }
        case Kind::Reset: requestPvpTrainingReset(); break;
        case Kind::Artes:
            // The artes page is one of the battle menu's, so this page makes way for it.
            closeTrainingPage();
            requestPvpTrainingArtesMenu();
            break;
        case Kind::ChangeFighters:
            closeTrainingPage();
            if (together) {
                sendTrainingCommand({.kind = TrainingCommand::Kind::Leave});
                break;
            }
            after_duel_ = After::Training;
            cutMatchShort();
            break;
        case Kind::Players:
            closeTrainingPage();
            cutMatchShort();
            break;
        case Kind::Close: closeTrainingPage(); break;
    }
}

void DebugOverlay::noteTraining(std::string text) {
    training_notice_ = std::move(text);
    training_switched_at_ = std::chrono::steady_clock::now();
}

void DebugOverlay::updateTrainingTogether(bool reset) {
    if (reset && matchView().phase != MatchPhase::Leaving) {
        sendTrainingCommand({.kind = TrainingCommand::Kind::Reset});
    }
    for (const TrainingChange& change : takeTrainingChanges()) {
        noteTraining(std::format("{}  \xc2\xb7  {}", onlineNames()[change.player], change.text));
    }
}

void DebugOverlay::endTrainingTogether() {
    online_training_rules_ = trainingRules();
    setTrainingRules(own_training_rules_);
    setPvpTraining(false, kTrainingStand);
}

void DebugOverlay::drawArtesPageHint() {
    // The battle menu's artes page: its L1 and R1 pages list the allies' artes, and a shortcut set from them does
    // nothing in a duel, which has no ally (RaeveinFG, 2026-12-20). The word tells whose list is open: 0 player 1's
    // own, 1 and on an ally's (snapshot diff, 2026-12-20: 0 on Jude's list, 1 on Ludger's, twice each). Not confirmed
    // outside that one session, so each change is logged.
    constexpr std::uint32_t kArtePageMember = 0x011ae08c;
    const std::optional<std::uint32_t> member = readGuestWord(kArtePageMember);
    static std::optional<std::uint32_t> logged_member;
    if (member != logged_member) {
        logged_member = member;
        logInfo("TRAINING: arte page member word {}", member ? std::to_string(*member) : "unreadable");
    }
    if (member.value_or(0) == 0u) return;
    // Just above the page's description box.
    drawPlate("Pay attention to who is selected for your Artes tab", 612.0f, IM_COL32(0xfb, 0x92, 0x3c, 0xff),
              IM_COL32(40, 8, 8, 210));
}

void DebugOverlay::drawQuestionPlate(bool in_menu) const {
    if (!online_waiting_ || !online_menu_ || !online_menu_->question()) return;
    const bool training = online_menu_->question()->wish == net::Wish::Training;
    const auto waited = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() -
                                                                         online_menu_->questionSince());
    const auto left = std::max(net::PlayerList::kAnswerWithin - waited, 0s);
    drawPlate(std::format("{} wants to {} with you   \xc2\xb7   {} to answer   \xc2\xb7   {} s",
                          online_menu_->otherName(), training ? "train" : "play a match",
                          in_menu ? "Close this menu" : "Hold Select", left.count()),
              194.0f, IM_COL32(0x1c, 0x10, 0x33, 0xff), IM_COL32(0xfd, 0xe6, 0x8a, 0xf5), 25.0f);
}

void DebugOverlay::drawTrainingHud() {
    // The page and the F2 window show the same.
    if (!pvpTraining() || training_page_ || online_question_open_ || pvpVisible()) return;
    if (trainingShows(TrainingOption::FrameMeter)) drawFrameMeter(frameMeter());
    if (trainingShows(TrainingOption::AttackData)) drawAttackData(attackData());
    if (trainingShows(TrainingOption::InputHistory)) {
        const std::array<InputHistory, 2> inputs = inputHistory();
        drawInputHistory(inputs[0], 0);
        // A dummy or the CPU presses nothing worth reading.
        const bool two_players = pvpTrainingTogether() || training_behaviour_ == TrainingBehaviour::Human;
        if (two_players) drawInputHistory(inputs[1], 1);
    }
    drawQuestionPlate(false);
    if (const std::optional<DummyTake> take = dummyTake()) {
        drawTrainingLine(takeText(*take), true);
        return;
    }
    if (online_waiting_ && online_menu_->page() == OnlinePage::Waiting) {
        drawTrainingLine(std::format("The training ends, {} is next", online_menu_->otherName()), true);
        return;
    }
    const bool lit = training_switched_at_ && std::chrono::steady_clock::now() - *training_switched_at_ < 3s;
    constexpr std::string_view kKeys = "Hold Select: settings   \xc2\xb7   L3 + R3: reset";
    if (lit && !training_notice_.empty()) {
        drawTrainingLine(training_notice_, true);
    } else if (pvpTrainingTogether()) {
        drawTrainingLine(kKeys, false);
    } else if (online_waiting_ && !lit) {
        const bool training = online_wish_ == net::Wish::Training;
        drawTrainingLine(
                std::format("Waiting for {}   \xc2\xb7   {}", training ? "somebody to train with" : "a match", kKeys),
                false);
    } else {
        drawTrainingLine(std::format("Opponent: {}   \xc2\xb7   {}   \xc2\xb7   F8: artes",
                                     opponentText(training_behaviour_), kKeys),
                         lit);
    }
}

}  // namespace tox2
