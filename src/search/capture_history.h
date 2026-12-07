#pragma once

#include "core/bit_board.h"
#include "core/board_defs.h"
#include "movegen/move_types.h"
#include "search/history_moves.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace search {

/* capture history - indexed by [piece][to][captured piece]
 * scores how well a capture performs - captures causing a beta cutoff are rewarded and
 * the captures searched before it are penalized */
class CaptureHistory {
public:
    int32_t get(const BitBoard& board, movegen::Move move) const
    {
        const auto [piece, captured] = getPieces(board, move);
        return m_table[piece][move.toPos()][captured];
    }

    void update(const BitBoard& board, movegen::Move move, int32_t bonus)
    {
        /* only captures */
        if (!move.isCapture()) {
            return; // nothing to do
        }

        const auto [piece, captured] = getPieces(board, move);
        applyHistoryBonus(m_table[piece][move.toPos()][captured], bonus);
    }

    void reset()
    {
        for (auto& pieceTable : m_table) {
            std::ranges::fill(pieceTable, CapturedHistory {});
        }
    }

private:
    /* the moving piece and the colorless captured piece */
    static std::pair<Piece, ColorlessPiece> getPieces(const BitBoard& board, movegen::Move move)
    {
        const Piece piece = board.getAttackerAtSquare(move.fromSquare(), board.player).value();

        /* en passant captures a pawn that is not on the target square */
        if (move.takeEnPessant()) {
            return { piece, Pawn };
        }

        const Piece target = board.getTargetAtSquare(move.toSquare(), board.player).value();
        return { piece, static_cast<ColorlessPiece>(target % magic_enum::enum_count<ColorlessPiece>()) };
    }

    using CapturedHistory = std::array<int16_t, magic_enum::enum_count<ColorlessPiece>()>;
    std::array<std::array<CapturedHistory, s_amountSquares>, s_amountPieces> m_table {};
};

}
