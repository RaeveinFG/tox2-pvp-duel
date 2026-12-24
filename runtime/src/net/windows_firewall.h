#pragma once

// Whether Windows lets the packets of other PCs reach this program. Windows asks the player when a program waits for
// packets for the first time, and a full-screen game can hide the question; closed without an answer, it counts as a
// no and does not come back. The rules are only read here, never changed.

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace tox2::net {

enum class FirewallRule : std::uint8_t {
    Unknown,  // the rules cannot be read, as on other systems
    None,     // the player has not answered yet
    Allowed,
    Blocked,
};

// What the rules say about UDP packets to `program`. They are the texts Windows keeps, such as
// "v2.10|Action=Block|Active=TRUE|Dir=In|Protocol=17|Profile=Public|App=C:\game.exe|Name=game|". As in Windows, one
// rule that blocks counts more than any that allow.
FirewallRule firewallRuleFor(std::span<const std::wstring> rules, std::wstring_view program);

// The same for this program and this PC. Takes a few milliseconds.
FirewallRule firewallRule();

std::string_view firewallRuleText(FirewallRule rule);

}  // namespace tox2::net
