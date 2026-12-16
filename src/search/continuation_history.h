#pragma once

#include "core/board_defs.h"
#include "search/history_moves.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace search {

/* history of a move given a previous move - indexed by [piece][to] of the current move */
using PieceToHistory = std::array<std::array<int16_t, s_amountSquares>, s_amountPieces>;

/* continuation entries for the previous moves (1, 2 and 4 plies back)
 * null if there's no previous move (root or null move) */
static constexpr auto s_continuationOffsets = std::to_array<uint8_t>({ 1, 2, 4 });
static constexpr uint8_t s_continuationPlies { s_continuationOffsets.size() };
using ContinuationEntries = std::array<PieceToHistory*, s_continuationPlies>;

/* continuation history - indexed by [prevPiece][prevTo][piece][to]
 * scores how well a quiet move performs as a follow up to a previous move */
class ContinuationHistory {
public:
    PieceToHistory& getEntry(Piece prevPiece, uint8_t prevTo)
    {
        return m_table[prevPiece][prevTo];
    }

    void reset()
    {
        for (auto& pieceTable : m_table) {
            for (auto& entry : pieceTable) {
                std::ranges::fill(entry, std::array<int16_t, s_amountSquares> {});
            }
        }
    }

private:
    std::array<std::array<PieceToHistory, s_amountSquares>, s_amountPieces> m_table {};
};

/* sum of the continuation history scores for a quiet move */
constexpr int32_t getContinuationScore(const ContinuationEntries& entries, Piece piece, uint8_t to)
{
    int32_t score = 0;
    for (const auto* entry : entries) {
        if (entry != nullptr) {
            score += (*entry)[piece][to];
        }
    }

    return score;
}

}
