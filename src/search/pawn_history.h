#pragma once

#include "core/bit_board.h"
#include "core/zobrist_hashing.h"
#include "search/continuation_history.h"

#include <algorithm>
#include <array>
#include <cstdint>

namespace search {

/* pawn history - indexed by [pawn structure][piece][to]
 * scores how well a quiet move performs in a given pawn structure. the pawns
 * decide which squares are safe and which plans make sense, so the same piece
 * move is often good or bad for as long as the pawn structure stays the same */
class PawnHistory {
public:
    static constexpr size_t s_size { 1024 };

    /* the pawns of both sides hashed into a table index
     * the black pawns are hashed first so swapped colours don't share an entry */
    static inline size_t index(const BitBoard& board)
    {
        const uint64_t key = core::splitMixHash(board.pieces(WhitePawn) ^ core::splitMixHash(board.pieces(BlackPawn)));
        return key & (s_size - 1);
    }

    PieceToHistory& getEntry(const BitBoard& board)
    {
        return m_table[index(board)];
    }

    const PieceToHistory& getEntry(const BitBoard& board) const
    {
        return m_table[index(board)];
    }

    void reset()
    {
        for (auto& entry : m_table) {
            for (auto& pieceTable : entry) {
                std::ranges::fill(pieceTable, int16_t {});
            }
        }
    }

private:
    static_assert((s_size & (s_size - 1)) == 0, "pawn history size must be a power of two");

    std::array<PieceToHistory, s_size> m_table {};
};

}
