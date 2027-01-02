#include "slash/text/line_break.hpp"

#include "slash/core/text.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace slash::text {
namespace {

enum class LbClass : std::uint8_t {
    BK,
    CR,
    LF,
    CM,
    ZWJ,
    WJ,
    GL,
    SP,
    ZW,
    OP,
    CL,
    CP,
    EX,
    IS,
    SY,
    NS,
    BA,
    BB,
    HY,
    QU,
    ID,
    SA,
    NU,
    PR,
    PO,
    AL,
};

bool is_combining_mark(char32_t c) noexcept {
    return (c >= 0x0300 && c <= 0x036F) || (c >= 0x1AB0 && c <= 0x1AFF) ||
           (c >= 0x1DC0 && c <= 0x1DFF) || (c >= 0x20D0 && c <= 0x20FF) ||
           (c >= 0xFE20 && c <= 0xFE2F) || (c >= 0xFE00 && c <= 0xFE0F) ||
           (c >= 0xE0100 && c <= 0xE01EF);
}

bool is_thai(char32_t c) noexcept {
    return c >= 0x0E00 && c <= 0x0E7F;
}

bool is_lao(char32_t c) noexcept {
    return c >= 0x0E80 && c <= 0x0EFF;
}

bool is_khmer(char32_t c) noexcept {
    return c >= 0x1780 && c <= 0x17FF;
}

bool is_myanmar(char32_t c) noexcept {
    return c >= 0x1000 && c <= 0x109F;
}

std::uint8_t sea_script_id(char32_t c) noexcept {
    if (is_thai(c)) {
        return 1U;
    }
    if (is_lao(c)) {
        return 2U;
    }
    if (is_khmer(c)) {
        return 3U;
    }
    if (is_myanmar(c)) {
        return 4U;
    }
    return 0U;
}

bool is_sea_digit(char32_t c) noexcept {
    return (c >= 0x0E50 && c <= 0x0E59) || (c >= 0x0ED0 && c <= 0x0ED9) ||
           (c >= 0x17E0 && c <= 0x17E9) || (c >= 0x1040 && c <= 0x1049);
}

bool is_sea_script(char32_t c) noexcept {
    return sea_script_id(c) != 0U;
}

bool is_sea_leading_vowel(char32_t c) noexcept {
    return (c >= 0x0E40 && c <= 0x0E44) || (c >= 0x0EC0 && c <= 0x0EC4) || c == 0x17C1 ||
           c == 0x17C2 || c == 0x17C3;
}

bool is_sea_dependent_mark(char32_t c) noexcept {
    if (is_thai(c)) {
        return c == 0x0E31 || (c >= 0x0E34 && c <= 0x0E3A) || (c >= 0x0E47 && c <= 0x0E4E) ||
               c == 0x0E30 || c == 0x0E32 || c == 0x0E33 || c == 0x0E45;
    }
    if (is_lao(c)) {
        return c == 0x0EB1 || (c >= 0x0EB4 && c <= 0x0EBC) || (c >= 0x0EC8 && c <= 0x0ECD) ||
               c == 0x0EB0 || c == 0x0EB2 || c == 0x0EB3;
    }
    if (is_khmer(c)) {
        return c >= 0x17B6 && c <= 0x17D3;
    }
    if (is_myanmar(c)) {
        return (c >= 0x102B && c <= 0x103E) || (c >= 0x1056 && c <= 0x1059);
    }
    return false;
}

bool is_sea_consonant(char32_t c) noexcept {
    if (is_thai(c)) {
        return c >= 0x0E01 && c <= 0x0E2E;
    }
    if (is_lao(c)) {
        return c >= 0x0E81 && c <= 0x0EAE;
    }
    if (is_khmer(c)) {
        return c >= 0x1780 && c <= 0x17A2;
    }
    if (is_myanmar(c)) {
        return c >= 0x1000 && c <= 0x1021;
    }
    return false;
}

bool is_cjk_ideograph(char32_t c) noexcept {
    return (c >= 0x2E80 && c <= 0x2FFF) || (c >= 0x3040 && c <= 0x30FF) ||
           (c >= 0x31F0 && c <= 0x31FF) || (c >= 0x3400 && c <= 0x4DBF) ||
           (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7AF) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x1F300 && c <= 0x1FAFF) ||
           (c >= 0x20000 && c <= 0x2FA1F);
}

LbClass classify(char32_t c) noexcept {
    if (c == U'\r') {
        return LbClass::CR;
    }
    if (c == U'\n') {
        return LbClass::LF;
    }
    if (c == 0x000B || c == 0x000C || c == 0x0085 || c == 0x2028 || c == 0x2029) {
        return LbClass::BK;
    }
    if (c == 0x200D) {
        return LbClass::ZWJ;
    }
    if (c == 0x2060 || c == 0xFEFF) {
        return LbClass::WJ;
    }
    if (c == 0x00A0 || c == 0x2011 || c == 0x202F || c == 0x0F0C) {
        return LbClass::GL;
    }
    if (c == 0x200B) {
        return LbClass::ZW;
    }
    if (c == U' ' || c == U'\t') {
        return LbClass::SP;
    }
    if (is_combining_mark(c)) {
        return LbClass::CM;
    }
    if (c == U'(' || c == U'[' || c == U'{' || c == 0x3008 || c == 0x300A || c == 0x300C ||
        c == 0x300E || c == 0x3010 || c == 0xFF08 || c == 0xFF3B || c == 0xFF5B) {
        return LbClass::OP;
    }
    if (c == U')' || c == U']' || c == U'}') {
        return LbClass::CP;
    }
    if (c == 0x3001 || c == 0x3002 || c == 0x3009 || c == 0x300B || c == 0x300D || c == 0x300F ||
        c == 0x3011 || c == 0xFF09 || c == 0xFF0C || c == 0xFF0E || c == 0xFF3D || c == 0xFF5D) {
        return LbClass::CL;
    }
    if (c == U'!' || c == U'?' || c == 0xFF01 || c == 0xFF1F) {
        return LbClass::EX;
    }
    if (c == U',' || c == U'.' || c == U':' || c == U';' || c == 0xFF1A || c == 0xFF1B) {
        return LbClass::IS;
    }
    if (c == U'/') {
        return LbClass::SY;
    }
    if (c == 0x30FB || c == 0x30FC || c == 0x3005 || c == 0x309B || c == 0x309C) {
        return LbClass::NS;
    }
    if (c == U'-') {
        return LbClass::HY;
    }
    if (c == 0x00AD || c == 0x2010 || c == 0x2013 || c == 0x2014 || c == U'|') {
        return LbClass::BA;
    }
    if (c == U'"' || c == U'\'') {
        return LbClass::QU;
    }
    if ((c >= U'0' && c <= U'9') || is_sea_digit(c)) {
        return LbClass::NU;
    }
    if (c == U'$' || c == 0x20AC || c == 0x00A3 || c == 0x00A5 || c == 0x20A9) {
        return LbClass::PR;
    }
    if (c == U'%' || c == 0x2030 || c == 0x00B0) {
        return LbClass::PO;
    }
    if (is_sea_script(c)) {
        return LbClass::SA;
    }
    if (is_cjk_ideograph(c)) {
        return LbClass::ID;
    }
    return LbClass::AL;
}

bool is_closing_no_break_before(LbClass cls) noexcept {
    return cls == LbClass::CL || cls == LbClass::CP || cls == LbClass::EX || cls == LbClass::IS ||
           cls == LbClass::SY || cls == LbClass::NS || cls == LbClass::PO;
}

bool sea_cluster_break(std::u32string_view text, std::size_t idx) noexcept {
    if (idx == 0U || idx >= text.size()) {
        return false;
    }
    const char32_t prev = text[idx - 1U];
    const char32_t curr = text[idx];
    const std::uint8_t prev_script = sea_script_id(prev);
    const std::uint8_t curr_script = sea_script_id(curr);
    if (prev_script == 0U || curr_script == 0U) {
        return false;
    }
    if (prev_script != curr_script) {
        return true;
    }
    if (is_sea_dependent_mark(curr)) {
        return false;
    }
    if (is_sea_leading_vowel(prev)) {
        return false;
    }
    if (prev == 0x17D2 || prev == 0x1039) {
        return false;
    }
    if (is_sea_leading_vowel(curr)) {
        return true;
    }
    if (is_sea_consonant(curr)) {
        if (is_sea_dependent_mark(prev)) {
            return true;
        }
        if (idx >= 2U && sea_script_id(text[idx - 2U]) == curr_script && is_sea_consonant(prev) &&
            is_sea_consonant(text[idx - 2U])) {
            return true;
        }
    }
    return false;
}

}

std::vector<BreakAction> uax14_break_opportunities(std::u32string_view text) {
    const std::size_t n = text.size();
    std::vector<BreakAction> actions(n + 1U, BreakAction::Prohibited);
    if (n == 0U) {
        return actions;
    }
    actions[n] = BreakAction::Mandatory;

    std::vector<LbClass> cls(n);
    for (std::size_t i = 0; i < n; ++i) {
        cls[i] = classify(text[i]);
    }

    for (std::size_t i = 1U; i < n; ++i) {
        const LbClass prev_raw = cls[i - 1U];
        const LbClass curr = cls[i];

        if (prev_raw == LbClass::BK || prev_raw == LbClass::LF) {
            actions[i] = BreakAction::Mandatory;
            continue;
        }
        if (prev_raw == LbClass::CR) {
            actions[i] = (curr == LbClass::LF) ? BreakAction::Prohibited : BreakAction::Mandatory;
            continue;
        }
        if (curr == LbClass::BK || curr == LbClass::CR || curr == LbClass::LF ||
            curr == LbClass::SP || curr == LbClass::ZW) {
            actions[i] = BreakAction::Prohibited;
            continue;
        }
        if (prev_raw == LbClass::ZW) {
            actions[i] = BreakAction::Allowed;
            continue;
        }
        if (prev_raw == LbClass::ZWJ || curr == LbClass::CM || curr == LbClass::ZWJ) {
            actions[i] = BreakAction::Prohibited;
            continue;
        }
        if (prev_raw == LbClass::WJ || curr == LbClass::WJ) {
            actions[i] = BreakAction::Prohibited;
            continue;
        }
        if (is_closing_no_break_before(curr)) {
            actions[i] = BreakAction::Prohibited;
            continue;
        }

        std::size_t base_idx = i - 1U;
        while (base_idx > 0U && (cls[base_idx] == LbClass::CM || cls[base_idx] == LbClass::ZWJ)) {
            --base_idx;
        }
        const LbClass prev = cls[base_idx];

        if (prev_raw == LbClass::SP || prev == LbClass::SP) {
            std::size_t before_sp = base_idx;
            while (before_sp > 0U &&
                   (cls[before_sp] == LbClass::SP || cls[before_sp] == LbClass::CM ||
                    cls[before_sp] == LbClass::ZWJ)) {
                --before_sp;
            }
            if (cls[before_sp] == LbClass::OP) {
                actions[i] = BreakAction::Prohibited;
            } else {
                actions[i] = BreakAction::Allowed;
            }
            continue;
        }
        if (prev == LbClass::GL || curr == LbClass::GL) {
            actions[i] = BreakAction::Prohibited;
            continue;
        }
        if (prev == LbClass::OP || prev == LbClass::PR) {
            actions[i] = BreakAction::Prohibited;
            continue;
        }
        if (prev == LbClass::HY || prev == LbClass::BA) {
            actions[i] = (curr == LbClass::NU && prev == LbClass::HY) ? BreakAction::Prohibited
                                                                      : BreakAction::Allowed;
            continue;
        }
        if (prev == LbClass::SY && curr != LbClass::NU) {
            actions[i] = BreakAction::Allowed;
            continue;
        }
        if (prev == LbClass::SA && curr == LbClass::SA) {
            actions[i] =
                sea_cluster_break(text, i) ? BreakAction::Allowed : BreakAction::Prohibited;
            continue;
        }
        if (prev == LbClass::ID || curr == LbClass::ID) {
            actions[i] = BreakAction::Allowed;
            continue;
        }
        if ((prev == LbClass::SA) != (curr == LbClass::SA)) {
            actions[i] = BreakAction::Allowed;
            continue;
        }
        actions[i] = BreakAction::Prohibited;
    }

    return actions;
}

std::vector<std::uint32_t> line_break_offsets_utf8(std::string_view utf8) {
    std::u32string u32;
    std::vector<std::uint32_t> byte_offsets;
    u32.reserve(utf8.size());
    byte_offsets.reserve(utf8.size() + 1U);
    std::size_t byte_pos = 0;
    while (byte_pos < utf8.size()) {
        byte_offsets.push_back(static_cast<std::uint32_t>(byte_pos));
        u32.push_back(next_utf8(utf8, byte_pos));
    }
    byte_offsets.push_back(static_cast<std::uint32_t>(utf8.size()));

    const std::vector<BreakAction> actions = uax14_break_opportunities(u32);
    std::vector<std::uint32_t> breaks;
    const std::size_t count = std::min(actions.size(), byte_offsets.size());
    for (std::size_t i = 1U; i < count; ++i) {
        if (actions[i] != BreakAction::Prohibited) {
            breaks.push_back(byte_offsets[i]);
        }
    }
    return breaks;
}

bool may_break_uax14(char32_t before, char32_t after) {
    const std::array<char32_t, 2> pair{before, after};
    const std::vector<BreakAction> actions =
        uax14_break_opportunities(std::u32string_view(pair.data(), pair.size()));
    return actions.size() >= 2U && actions[1] != BreakAction::Prohibited;
}

}
