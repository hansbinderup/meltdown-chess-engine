#pragma once

#include "core/board_defs.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>

/*
 * Castling setup of the current game
 *
 * Supports both standard chess and Chess960 (FRC/DFRC), where the king and the castling rooks can start on any file.
 * Castling always ends with the same king and rook squares as in standard chess:
 *   king side:  king on g-file, rook on f-file
 *   queen side: king on c-file, rook on d-file
 *
 * The setup is set when a position is parsed (see FenParser). It is thread local, so positions can be
 * parsed on several threads at once (eg. the tuner traces books on all cores). The evaluator copies
 * the setup of the thread that starts a search to all search threads.
 * In standard chess the setup is equal to the default one, so the hot path behaves exactly as before.
 *
 * Castle moves are encoded as king from -> king destination with a castle flag, also in Chess960.
 * This keeps standard chess moves (and therefore all search tables) unchanged. Note that the king
 * destination can be equal to the king origin in Chess960 - the castle flag keeps the move unique.
 * The UCI notation (king takes rook in Chess960 mode) is only applied when moves are printed/parsed.
 */

namespace core {

/* index of a castle type: white king side, white queen side, black king side, black queen side */
constexpr uint8_t castleIndex(CastleType castle)
{
    return static_cast<uint8_t>(std::countr_zero(static_cast<uint8_t>(castle)));
}

constexpr std::array<CastleType, 4> s_castleTypes { CastleWhiteKingSide, CastleWhiteQueenSide, CastleBlackKingSide, CastleBlackQueenSide };
constexpr std::array<BoardPosition, 4> s_castleKingTo { G1, C1, G8, C8 };
constexpr std::array<BoardPosition, 4> s_castleRookTo { F1, D1, F8, D8 };

struct CastlingConfig {
    std::array<BoardPosition, 4> kingFrom {};
    std::array<BoardPosition, 4> rookFrom {};

    /* squares that must be empty for castling (king and rook paths, excluding the castling king and rook) */
    std::array<uint64_t, 4> emptyMask {};

    /* squares the king passes, including origin and destination, that must not be attacked */
    std::array<uint64_t, 4> safeMask {};

    /* castling rights to remove when a piece moves from or to the square */
    std::array<uint8_t, s_amountSquares> rightsMask {};

    /* all squares between a and b on the same rank, both included */
    constexpr static uint64_t rankSpan(BoardPosition a, BoardPosition b)
    {
        const uint8_t lo = std::min<uint8_t>(a, b);
        const uint8_t hi = std::max<uint8_t>(a, b);

        /* NOTE: wraps around for hi == 63, which still gives the correct mask */
        return (2ULL << hi) - (1ULL << lo);
    }

    constexpr static CastlingConfig create(const std::array<BoardPosition, 4>& kingFrom, const std::array<BoardPosition, 4>& rookFrom)
    {
        CastlingConfig config;
        config.kingFrom = kingFrom;
        config.rookFrom = rookFrom;

        for (uint8_t i = 0; i < 4; i++) {
            const uint64_t kingSquare = 1ULL << kingFrom[i];
            const uint64_t rookSquare = 1ULL << rookFrom[i];

            config.safeMask[i] = rankSpan(kingFrom[i], s_castleKingTo[i]);
            config.emptyMask[i] = (config.safeMask[i] | rankSpan(rookFrom[i], s_castleRookTo[i])) & ~(kingSquare | rookSquare);

            config.rightsMask[kingFrom[i]] |= s_castleTypes[i];
            config.rightsMask[rookFrom[i]] |= s_castleTypes[i];
        }

        return config;
    }

    constexpr static CastlingConfig standard()
    {
        return create({ E1, E1, E8, E8 }, { H1, A1, H8, A8 });
    }

    constexpr bool isStandard() const
    {
        return kingFrom == standard().kingFrom && rookFrom == standard().rookFrom;
    }
};

/* castling setup of the current game (per thread - see above) */
constinit inline thread_local CastlingConfig s_castling = CastlingConfig::standard();

/* UCI_Chess960: use king takes rook notation for castle moves
 * NOTE: shared by all threads - only set by the UCI option while no search is running */
constinit inline bool s_chess960 = false;

}
