#include "core/frame_meter.h"

#include <algorithm>
#include <cstddef>

#include "core/versus_rules.h"

namespace tox2 {

namespace {

constexpr bool isStepping(std::uint32_t action) {
    constexpr std::uint32_t kSideStep = 0xfu, kBackstep = 0x10u;
    return action == kSideStep || action == kBackstep;
}

// Hit, blocked, down, or on the way out of that: an air recovery can be started in the air, but nothing else before
// its end.
constexpr bool isStunned(std::uint32_t action) {
    constexpr std::uint32_t kAirRecovery = 0x1cu;
    return isReacting(action) || action == kAirRecovery;
}

// A string of the same attack goes back to its first action, or to an earlier frame of the running one.
constexpr bool startsAttack(const FighterFrame& before, const FighterFrame& now) {
    if (!isAttacking(now.action)) return false;
    if (!isAttacking(before.action) || before.attack != now.attack) return true;
    if (now.action == before.action) return now.action_frame < before.action_frame;
    return isAction(now.action, ActorAction::AttackStart);
}

// Whether the fighter was hit, or blocked a hit, since the frame before. Falling, lying and getting up follow by
// themselves.
constexpr bool wasTouched(const FighterFrame& before, const FighterFrame& now) {
    if (!isReacting(now.action)) return false;
    if (!isReacting(before.action)) return true;
    if (now.action == before.action) return now.action_frame < before.action_frame;
    return !isOnGround(now.action);
}

}  // namespace

FrameState FrameMeter::stateOf(Fighter& fighter, int player, const FighterFrame& now, bool starts) {
    if (starts) {
        fighter.numbers = {.attack = now.attack};
        fighter.since_active = 0;
    }
    if (!isAttacking(now.action)) {
        fighter.numbers.over = fighter.numbers.total > 0;
        return isStunned(now.action) ? FrameState::Stun : isStepping(now.action) ? FrameState::Step : FrameState::Free;
    }
    FrameNumbers& numbers = fighter.numbers;
    ++numbers.total;
    if (!now.hits) {
        if (numbers.active == 0) return FrameState::Startup;
        ++fighter.since_active;
        return FrameState::Recovery;
    }
    ++numbers.active;
    if (numbers.first_active == 0) numbers.first_active = numbers.total;
    // The attack was not over: what looked like its recovery led to this hit.
    for (int i = 1; i <= std::min({fighter.since_active, count_, kKept}); ++i) {
        history_[player][(count_ - i) % kKept].state = FrameState::Startup;
    }
    fighter.since_active = 0;
    return FrameState::Active;
}

void FrameMeter::push(const std::array<FrameCell, 2>& cells) {
    for (std::size_t player = 0; player < cells.size(); ++player) history_[player][count_ % kKept] = cells[player];
    ++count_;
}

void FrameMeter::frame(const std::array<FighterFrame, 2>& fighters, float speed) {
    // Counting starts with the attack, so what an earlier hit left over does not make the same attack a frame longer.
    if (startsAttack(fighters_[0].last, fighters[0]) || startsAttack(fighters_[1].last, fighters[1])) part_ = 0.0f;
    constexpr float kRounding = 0.001f;
    part_ += std::min(speed, 1.0f);
    if (part_ < 1.0f - kRounding) return;
    part_ = std::max(part_ - 1.0f, 0.0f);
    ++now_;

    const bool pause = std::ranges::none_of(fighters, [](const FighterFrame& fighter) {
        return isAttacking(fighter.action) || isStunned(fighter.action) || isStepping(fighter.action);
    });
    if (!pause) {
        if (idle_ > kPause) {
            count_ = 0;
        } else {
            // A short pause belongs to the exchange, and its length says how long both could act.
            for (int i = 0; i < idle_; ++i) push({});
        }
        idle_ = 0;
    }

    std::array<FrameCell, 2> cells;
    std::array<FrameState, 2> before{};
    std::array<bool, 2> starts{};
    std::array<int, 2> frames_before{};  // of the running attack, up to the frame before
    for (int player = 0; player < 2; ++player) {
        Fighter& fighter = fighters_[player];
        const FighterFrame& now = fighters[player];
        before[player] = fighter.state;
        frames_before[player] = fighter.numbers.total;
        starts[player] = startsAttack(fighter.last, now);
        fighter.state = stateOf(fighter, player, now, starts[player]);
        cells[player] = {.state = fighter.state, .shot = now.shot, .untouchable = now.untouchable};
    }
    if (pause) {
        ++idle_;
    } else {
        push(cells);
    }

    for (int player = 0; player < 2; ++player) {
        if (!wasTouched(fighters_[player].last, fighters[player])) continue;
        const int attacker = 1 - player;
        exchange_ = Exchange{.attacker = attacker, .free_at = {}};
        // The contact asks for the reaction, and the fighter goes into it with their next update.
        constexpr int kReactionAfter = 1;
        FrameNumbers& numbers = fighters_[attacker].numbers;
        const bool attacked = before[attacker] == FrameState::Startup || before[attacker] == FrameState::Active ||
                              before[attacker] == FrameState::Recovery;
        const int contact = frames_before[attacker] + 1 - kReactionAfter;
        if (attacked && !starts[attacker] && numbers.lands == 0) numbers.lands = std::max(contact, 0);
    }
    if (exchange_) {
        const int attacker = exchange_->attacker;
        // On to the next attack without having been able to act: nothing to compare.
        if (starts[attacker] && !exchange_->free_at[attacker] && before[attacker] != FrameState::Free) {
            exchange_.reset();
        } else {
            for (int player = 0; player < 2; ++player) {
                const FrameState state = fighters_[player].state;
                const bool can_act =
                        state == FrameState::Free || (before[player] == FrameState::Stun && state != FrameState::Stun);
                if (can_act && !exchange_->free_at[player]) exchange_->free_at[player] = now_;
            }
        }
    }
    for (std::size_t player = 0; player < fighters.size(); ++player) fighters_[player].last = fighters[player];
}

std::optional<int> FrameMeter::advantage(int player) const {
    if (!exchange_ || !exchange_->free_at[0] || !exchange_->free_at[1]) return std::nullopt;
    return *exchange_->free_at[1 - player] - *exchange_->free_at[player];
}

}  // namespace tox2
