#pragma once

#include "core/board_defs.h"
#include <cstdint>
#include <stdint.h>

namespace evaluation {

/*
 * these values seem pretty standard for a few engines out there
 * borrow them for now and consider if they should be tunable (probably not)
 *
 * NOTE: SCB -> Single Color Bishop
 */
enum ScaleFactor : uint8_t {
    Draw = 0,
    PawnBonus = 8,
    NoPawnsMinorLead = 8,
    NoPawnsSmallLead = 28,
    ScbBishopsOnly = 64,
    ScbOneKnight = 106,
    ScbOneRook = 96,
    ScbBase = 44,
    ScbPieceBonus = 6,
    RookOneFlank = 72,
    LoneQueen = 88,
    BaseScale = 96,
    Normal = 128,
    LargePawnAdv = 144,
};

/* mg and eg scores packed into a single integer: value = eg * 2^16 + mg
 * this allows both halves to be added, subtracted and multiplied with a single instruction
 * NOTE: mg is stored as a signed value, so a negative mg "borrows" from eg - this is undone
 *       when extracting eg by rounding (adding 0x8000) before shifting */
struct TermScore {
    int32_t value;

    constexpr TermScore()
        : value(0)
    {
    }

    constexpr TermScore(int16_t mg, int16_t eg)
        : value(static_cast<int32_t>(static_cast<uint32_t>(eg) << 16) + mg)
    {
    }

    [[nodiscard]] constexpr int16_t mg() const
    {
        return static_cast<int16_t>(static_cast<uint16_t>(static_cast<uint32_t>(value)));
    }

    [[nodiscard]] constexpr int16_t eg() const
    {
        return static_cast<int16_t>(static_cast<uint16_t>((static_cast<uint32_t>(value) + 0x8000) >> 16));
    }

    [[nodiscard]] constexpr Score phaseScore(uint8_t phase, uint8_t egFactor) const
    {
        return ((this->mg() * phase)
                   + (this->eg() * (s_middleGamePhase - phase) * egFactor / ScaleFactor::Normal))
            / s_middleGamePhase;
    }

    [[nodiscard]] constexpr Score phaseScore(uint8_t phase) const
    {
        return phaseScore(phase, ScaleFactor::Normal);
    }

    /* NOTE: arithmetic is done on the unsigned representation to get well defined wrap around */
    constexpr TermScore& operator+=(const TermScore& other) noexcept
    {
        value = static_cast<int32_t>(static_cast<uint32_t>(value) + static_cast<uint32_t>(other.value));
        return *this;
    }

    constexpr TermScore& operator-=(const TermScore& other) noexcept
    {
        value = static_cast<int32_t>(static_cast<uint32_t>(value) - static_cast<uint32_t>(other.value));
        return *this;
    }

    constexpr TermScore& operator*=(int multiply) noexcept
    {
        value = static_cast<int32_t>(static_cast<uint32_t>(value) * static_cast<uint32_t>(multiply));
        return *this;
    }

    constexpr TermScore operator+(const TermScore& other) const noexcept
    {
        TermScore result = *this;
        result += other;
        return result;
    }

    constexpr TermScore operator-(const TermScore& other) const noexcept
    {
        TermScore result = *this;
        result -= other;
        return result;
    }

    constexpr TermScore operator*(int multiply) const noexcept
    {
        TermScore result = *this;
        result *= multiply;
        return result;
    }
};
}
