// Copyright (c) 2026 C. Klukas. All rights reserved.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ck::todo::utf8 {

inline constexpr char32_t replacement_char = U'\uFFFD';

inline bool is_continuation(unsigned char b) noexcept {
    return (b & 0xC0U) == 0x80U;
}

inline char32_t decode(std::string_view input, std::size_t& position) noexcept {
    if (position >= input.size()) return replacement_char;
    const unsigned char b0 = static_cast<unsigned char>(input[position]);
    if (b0 < 0x80U) {
        ++position;
        return static_cast<char32_t>(b0);
    }
    if ((b0 & 0xE0U) == 0xC0U) {
        if (position + 1 >= input.size()) {
            ++position;
            return replacement_char;
        }
        const unsigned char b1 = static_cast<unsigned char>(input[position + 1]);
        if (!is_continuation(b1)) {
            ++position;
            return replacement_char;
        }
        const char32_t cp = (static_cast<char32_t>(b0 & 0x1FU) << 6U) | static_cast<char32_t>(b1 & 0x3FU);
        if (cp < 0x80U) {
            ++position;
            return replacement_char;
        }
        position += 2;
        return cp;
    }
    if ((b0 & 0xF0U) == 0xE0U) {
        if (position + 2 >= input.size()) {
            ++position;
            return replacement_char;
        }
        const unsigned char b1 = static_cast<unsigned char>(input[position + 1]);
        const unsigned char b2 = static_cast<unsigned char>(input[position + 2]);
        if (!is_continuation(b1) || !is_continuation(b2)) {
            ++position;
            return replacement_char;
        }
        const char32_t cp = (static_cast<char32_t>(b0 & 0x0FU) << 12U) |
                            (static_cast<char32_t>(b1 & 0x3FU) << 6U) |
                            static_cast<char32_t>(b2 & 0x3FU);
        if (cp < 0x800U || (cp >= 0xD800U && cp <= 0xDFFFU)) {
            ++position;
            return replacement_char;
        }
        position += 3;
        return cp;
    }
    if ((b0 & 0xF8U) == 0xF0U) {
        if (position + 3 >= input.size()) {
            ++position;
            return replacement_char;
        }
        const unsigned char b1 = static_cast<unsigned char>(input[position + 1]);
        const unsigned char b2 = static_cast<unsigned char>(input[position + 2]);
        const unsigned char b3 = static_cast<unsigned char>(input[position + 3]);
        if (!is_continuation(b1) || !is_continuation(b2) || !is_continuation(b3)) {
            ++position;
            return replacement_char;
        }
        const char32_t cp = (static_cast<char32_t>(b0 & 0x07U) << 18U) |
                            (static_cast<char32_t>(b1 & 0x3FU) << 12U) |
                            (static_cast<char32_t>(b2 & 0x3FU) << 6U) |
                            static_cast<char32_t>(b3 & 0x3FU);
        if (cp < 0x10000U || cp > 0x10FFFFU) {
            ++position;
            return replacement_char;
        }
        position += 4;
        return cp;
    }
    ++position;
    return replacement_char;
}

inline bool is_valid(std::string_view input) noexcept {
    std::size_t pos = 0;
    while (pos < input.size()) {
        const std::size_t start = pos;
        const char32_t cp = decode(input, pos);
        if (cp == replacement_char) {
            // Check whether input literally contained U+FFFD (EF BF BD)
            if (pos - start != 3 ||
                static_cast<unsigned char>(input[start]) != 0xEFU ||
                static_cast<unsigned char>(input[start + 1]) != 0xBFU ||
                static_cast<unsigned char>(input[start + 2]) != 0xBDU) {
                return false;
            }
        }
    }
    return true;
}

inline void encode(char32_t cp, std::string& out) {
    if (cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
        cp = replacement_char;
    }
    if (cp < 0x80U) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800U) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp < 0x10000U) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

}  // namespace ck::todo::utf8
