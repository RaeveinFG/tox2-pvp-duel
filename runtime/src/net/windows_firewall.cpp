#include "net/windows_firewall.h"

#include <algorithm>
#include <vector>

#include "core/fatal.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace tox2::net {
namespace {

// Windows writes a path as it was started, so the case of its letters can differ from the file's.
bool samePath(std::wstring_view a, std::wstring_view b) {
    const auto lower = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c; };
    return std::ranges::equal(a, b, {}, lower, lower);
}

struct Rule {
    bool active = false;
    bool incoming = false;
    bool allows = false;
    bool blocks = false;
    bool udp = true;  // without a protocol a rule is for all of them
    std::wstring_view program;
};

Rule parseRule(std::wstring_view text) {
    Rule rule;
    while (!text.empty()) {
        const std::size_t end = std::min(text.find(L'|'), text.size());
        const std::wstring_view field = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const std::size_t equals = field.find(L'=');
        if (equals == std::wstring_view::npos) continue;
        const std::wstring_view name = field.substr(0, equals);
        const std::wstring_view value = field.substr(equals + 1);
        if (name == L"Active") rule.active = value == L"TRUE";
        if (name == L"Dir") rule.incoming = value == L"In";
        if (name == L"Action") {
            rule.allows = value == L"Allow";
            rule.blocks = value == L"Block";
        }
        if (name == L"Protocol") rule.udp = value == L"17";
        if (name == L"App") rule.program = value;
    }
    return rule;
}

#if defined(_WIN32)
// Empty when they cannot be read.
std::vector<std::wstring> readRules() {
    constexpr const wchar_t* kKey =
            L"SYSTEM\\CurrentControlSet\\Services\\SharedAccess\\Parameters\\FirewallPolicy\\FirewallRules";
    std::vector<std::wstring> rules;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return rules;
    DWORD longest_name = 0;
    DWORD longest_value = 0;
    if (RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &longest_name,
                         &longest_value, nullptr, nullptr) == ERROR_SUCCESS) {
        std::wstring name(longest_name + 1, L'\0');
        std::wstring value(longest_value / sizeof(wchar_t) + 1, L'\0');
        for (DWORD i = 0;; ++i) {
            auto name_length = static_cast<DWORD>(name.size());
            auto bytes = static_cast<DWORD>(value.size() * sizeof(wchar_t));
            DWORD type = 0;
            const LSTATUS status = RegEnumValueW(key, i, name.data(), &name_length, nullptr, &type,
                                                 reinterpret_cast<BYTE*>(value.data()), &bytes);
            // A rule that became longer in between is left out; the next look has it.
            if (status == ERROR_MORE_DATA) continue;
            if (status != ERROR_SUCCESS) break;
            if (type != REG_SZ) continue;
            const std::wstring_view text(value.data(), bytes / sizeof(wchar_t));
            rules.emplace_back(text.substr(0, text.find(L'\0')));
        }
    }
    RegCloseKey(key);
    return rules;
}
#endif

}  // namespace

FirewallRule firewallRuleFor(std::span<const std::wstring> rules, std::wstring_view program) {
    FirewallRule found = FirewallRule::None;
    for (const std::wstring& text : rules) {
        const Rule rule = parseRule(text);
        if (!rule.active || !rule.incoming || !rule.udp || !samePath(rule.program, program)) continue;
        if (rule.blocks) return FirewallRule::Blocked;
        if (rule.allows) found = FirewallRule::Allowed;
    }
    return found;
}

FirewallRule firewallRule() {
#if defined(_WIN32)
    const std::vector<std::wstring> rules = readRules();
    if (rules.empty()) return FirewallRule::Unknown;
    return firewallRuleFor(rules, executablePath().wstring());
#else
    return FirewallRule::Unknown;
#endif
}

std::string_view firewallRuleText(FirewallRule rule) {
    switch (rule) {
        case FirewallRule::Unknown: break;
        case FirewallRule::None: return "no rule for this program yet, Windows may ask";
        case FirewallRule::Allowed: return "this program is allowed";
        case FirewallRule::Blocked: return "this program is blocked";
    }
    return "its rules cannot be read";
}

}  // namespace tox2::net
