#pragma once

#include "core/bit_board.h"
#include "search/history_moves.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace search {

/* capture history - indexed by [piece][to][captured]
 * noisy moves causing a beta cutoff are rewarded and the noisy moves searched
 * before it are penalized. non-capturing promotions use their own captured slot */
class CaptureHistory {
public:
    int32_t get(Piece piece, movegen::Move move, uint8_t captured) const
    {
        return m_table[piece][move.toPos()][captured];
    }

    void update(Piece piece, movegen::Move move, uint8_t captured, int32_t bonus)
    {
        applyHistoryBonus(m_table[piece][move.toPos()][captured], bonus);
    }

    void reset()
    {
        for (auto& pieceTable : m_table) {
            std::ranges::fill(pieceTable, CapturedEntry {});
        }
    }

    /* the colorless type of the captured piece - s_noCapture if the move doesn't capture */
    static uint8_t capturedType(const BitBoard& board, movegen::Move move)
    {
        if (!move.isCapture()) {
            return s_noCapture;
        }

        if (move.takeEnPessant()) {
            return Pawn;
        }

        const auto target = board.getTargetAtSquare(move.toSquare(), board.player);
        return target.has_value() ? target.value() % s_coloredPieces : s_noCapture;
    }

private:
    static constexpr uint8_t s_coloredPieces { s_amountPieces / 2 };
    static constexpr uint8_t s_noCapture { s_coloredPieces };

    using CapturedEntry = std::array<int16_t, s_coloredPieces + 1>;
    std::array<std::array<CapturedEntry, s_amountSquares>, s_amountPieces> m_table {};
};

}
