#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace search {

namespace {

constexpr size_t lmrTableSize { 64 };

/* quiet values borrowed from Carp */
constexpr double lmrQuietBase { 0.75 };
constexpr double lmrQuietFactor { 2.25 };

/* noisy moves are reduced less than quiet moves - they are ordered by SEE and
 * capture history, so a late noisy move is less likely to be bad than a late quiet move */
constexpr double lmrNoisyBase { 0.75 };
constexpr double lmrNoisyFactor { 3.25 };

using LmrMoveCountEntry = std::array<uint8_t, lmrTableSize>;
using LmrTable = std::array<LmrMoveCountEntry, lmrTableSize>;

inline LmrTable createLmrTable(double base, double factor)
{
    LmrTable table {};

    for (uint8_t depth = 0; depth < lmrTableSize; depth++) {
        for (uint8_t moveCount = 0; moveCount < lmrTableSize; moveCount++) {
            table[depth][moveCount] = static_cast<uint8_t>(std::log(base + depth) * std::log(moveCount) / factor);
        }
    }

    return table;
}

const static inline auto s_lmrQuietTable = createLmrTable(lmrQuietBase, lmrQuietFactor);
const static inline auto s_lmrNoisyTable = createLmrTable(lmrNoisyBase, lmrNoisyFactor);

}

static inline uint8_t getLmrReduction(uint8_t depth, uint8_t moveCount)
{
    constexpr uint8_t minVal = lmrTableSize - 1;

    return s_lmrQuietTable[std::min(depth, minVal)][std::min(moveCount, minVal)];
}

static inline uint8_t getNoisyLmrReduction(uint8_t depth, uint8_t moveCount)
{
    constexpr uint8_t minVal = lmrTableSize - 1;

    return s_lmrNoisyTable[std::min(depth, minVal)][std::min(moveCount, minVal)];
}

}
