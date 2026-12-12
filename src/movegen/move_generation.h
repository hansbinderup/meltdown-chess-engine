#pragma once

#include "bishops.h"
#include "kings.h"
#include "knights.h"
#include "pawns.h"
#include "rooks.h"
#include "utils/bit_operations.h"

#include "core/bit_board.h"
#include "core/board_defs.h"
#include "core/castling.h"

namespace movegen {

namespace {

template<MoveType type>
constexpr static inline void generateKnightMoves(ValidMoves& validMoves, uint64_t knights, uint64_t ownOccupation, uint64_t theirOccupation)
{
    utils::bitIterate(knights, [&](BoardPosition from) {
        if constexpr (type == MovePseudoLegal) {
            const uint64_t moves = getKnightMoves(from) & ~ownOccupation;
            utils::bitIterate(moves, [&](BoardPosition pos) {
                const bool isCapture = utils::positionToSquare(pos) & theirOccupation;
                validMoves.addMove(Move::create(from, pos, isCapture));
            });
        } else if constexpr (type == MoveCapture || type == MoveNoisy) {
            const uint64_t moves = getKnightMoves(from) & theirOccupation;
            utils::bitIterate(moves, [&](BoardPosition pos) {
                validMoves.addMove(Move::create(from, pos, true));
            });
        } else {
            static_assert(false, "Missing move type implementation");
        }
    });
}

template<MoveType type>
constexpr static inline void generateRookMoves(ValidMoves& validMoves, uint64_t rooks, uint64_t ownOccupation, uint64_t theirOccupation)
{
    utils::bitIterate(rooks, [&](BoardPosition from) {
        if constexpr (type == MovePseudoLegal) {
            const uint64_t moves = getRookMoves(from, ownOccupation | theirOccupation) & ~ownOccupation;
            utils::bitIterate(moves, [&](BoardPosition pos) {
                const bool isCapture = utils::positionToSquare(pos) & theirOccupation;
                validMoves.addMove(Move::create(from, pos, isCapture));
            });
        } else if constexpr (type == MoveCapture || type == MoveNoisy) {
            const uint64_t moves = getRookMoves(from, ownOccupation | theirOccupation) & theirOccupation;
            utils::bitIterate(moves, [&](BoardPosition pos) {
                validMoves.addMove(Move::create(from, pos, true));
            });
        } else {
            static_assert(false, "Missing move type implementation");
        }
    });
}

template<MoveType type>
constexpr static inline void generateBishopMoves(ValidMoves& validMoves, uint64_t bishops, uint64_t ownOccupation, uint64_t theirOccupation)
{
    utils::bitIterate(bishops, [&](BoardPosition from) {
        if constexpr (type == MovePseudoLegal) {
            const uint64_t moves = getBishopMoves(from, ownOccupation | theirOccupation) & ~ownOccupation;
            utils::bitIterate(moves, [&](BoardPosition pos) {
                const bool isCapture = utils::positionToSquare(pos) & theirOccupation;
                validMoves.addMove(Move::create(from, pos, isCapture));
            });
        } else if constexpr (type == MoveCapture || type == MoveNoisy) {
            const uint64_t moves = getBishopMoves(from, ownOccupation | theirOccupation) & theirOccupation;
            utils::bitIterate(moves, [&](BoardPosition pos) {
                validMoves.addMove(Move::create(from, pos, true));
            });
        } else {
            static_assert(false, "Missing move type implementation");
        }
    });
}

template<MoveType type>
constexpr static inline void generateQueenMoves(ValidMoves& validMoves, uint64_t queens, uint64_t ownOccupation, uint64_t theirOccupation)
{
    generateRookMoves<type>(validMoves, queens, ownOccupation, theirOccupation);
    generateBishopMoves<type>(validMoves, queens, ownOccupation, theirOccupation);
}

template<MoveType type>
constexpr static inline void generateKingMoves(ValidMoves& validMoves, uint64_t king, uint64_t ownOccupation, uint64_t theirOccupation, uint64_t attacks)
{
    utils::bitIterate(king, [&](BoardPosition from) {
        if constexpr (type == MovePseudoLegal) {
            const uint64_t moves = s_kingsTable.at(from) & ~ownOccupation & ~attacks;
            utils::bitIterate(moves, [&](BoardPosition pos) {
                const bool isCapture = utils::positionToSquare(pos) & theirOccupation;
                validMoves.addMove(Move::create(from, pos, isCapture));
            });
        } else if constexpr (type == MoveCapture || type == MoveNoisy) {
            const uint64_t moves = s_kingsTable.at(from) & theirOccupation & ~attacks;
            utils::bitIterate(moves, [&](BoardPosition pos) {
                validMoves.addMove(Move::create(from, pos, true));
            });
        } else {
            static_assert(false, "Missing move type implementation");
        }
    });
}

template<Player player>
constexpr static inline void generateCastlingMove(ValidMoves& validMoves, uint64_t occupation, uint64_t attacks, CastleType castle)
{
    const auto& config = core::s_castling;
    const uint8_t index = core::castleIndex(castle);

    /* pieces in the way or king passing attacked squares - castling not allowed
     * NOTE: in Chess960 the castling rook can block an attack on the king destination. This is
     *       caught by the legality check after the move, like for all other king moves */
    if (!(occupation & config.emptyMask[index]) && !(attacks & config.safeMask[index])) {
        validMoves.addMove(Move::createCastle(config.kingFrom[index], core::s_castleKingTo[index], castle));
    }
}

template<Player player>
constexpr static inline void generateCastlingMoves(ValidMoves& validMoves, const BitBoard& board, uint64_t attacks)
{
    constexpr CastleType queenSide = player == PlayerWhite ? CastleWhiteQueenSide : CastleBlackQueenSide;
    constexpr CastleType kingSide = player == PlayerWhite ? CastleWhiteKingSide : CastleBlackKingSide;

    if (!(board.castlingRights & (queenSide | kingSide))) {
        return;
    }

    const uint64_t occupation = board.occupation[Both];

    if (board.castlingRights & queenSide) {
        generateCastlingMove<player>(validMoves, occupation, attacks, queenSide);
    }

    if (board.castlingRights & kingSide) {
        generateCastlingMove<player>(validMoves, occupation, attacks, kingSide);
    }
}

}

template<Player player, MoveType type>
constexpr static inline void getKnightMoves(ValidMoves& validMoves, const BitBoard& board)
{
    if constexpr (player == PlayerWhite) {
        generateKnightMoves<type>(validMoves, board.pieces[WhiteKnight], board.occupation[White], board.occupation[Black]);
    } else {
        generateKnightMoves<type>(validMoves, board.pieces[BlackKnight], board.occupation[Black], board.occupation[White]);
    }
}

template<Player player, MoveType type>
constexpr static inline void getRookMoves(ValidMoves& validMoves, const BitBoard& board)
{
    if constexpr (player == PlayerWhite) {
        generateRookMoves<type>(validMoves, board.pieces[WhiteRook], board.occupation[White], board.occupation[Black]);
    } else {
        generateRookMoves<type>(validMoves, board.pieces[BlackRook], board.occupation[Black], board.occupation[White]);
    }
}

template<Player player, MoveType type>
constexpr static inline void getBishopMoves(ValidMoves& validMoves, const BitBoard& board)
{
    if constexpr (player == PlayerWhite) {
        generateBishopMoves<type>(validMoves, board.pieces[WhiteBishop], board.occupation[White], board.occupation[Black]);
    } else {
        generateBishopMoves<type>(validMoves, board.pieces[BlackBishop], board.occupation[Black], board.occupation[White]);
    }
}

template<Player player, MoveType type>
constexpr static inline void getQueenMoves(ValidMoves& validMoves, const BitBoard& board)
{
    if constexpr (player == PlayerWhite) {
        generateQueenMoves<type>(validMoves, board.pieces[WhiteQueen], board.occupation[White], board.occupation[Black]);
    } else {
        generateQueenMoves<type>(validMoves, board.pieces[BlackQueen], board.occupation[Black], board.occupation[White]);
    }
}

template<Player player, MoveType type>
constexpr static inline void getKingMoves(ValidMoves& validMoves, const BitBoard& board, uint64_t attacks)
{
    if constexpr (player == PlayerWhite) {
        generateKingMoves<type>(validMoves, board.pieces[WhiteKing], board.occupation[White], board.occupation[Black], attacks);
    } else {
        generateKingMoves<type>(validMoves, board.pieces[BlackKing], board.occupation[Black], board.occupation[White], attacks);
    }
}

template<Player player, MoveType type>
constexpr static inline void getPawnMoves(ValidMoves& validMoves, const BitBoard& board)
{
    if constexpr (player == PlayerWhite) {
        getWhitePawnMoves<type>(validMoves, board.pieces[WhitePawn], board.occupation[White], board.occupation[Black]);
        if (board.enPessant.has_value()) {
            getWhiteEnPessantMoves(validMoves, board.pieces[WhitePawn], board.enPessant.value(), board.occupation[Both]);
        }
    } else {
        getBlackPawnMoves<type>(validMoves, board.pieces[BlackPawn], board.occupation[Black], board.occupation[White]);
        if (board.enPessant.has_value()) {
            getBlackEnPessantMoves(validMoves, board.pieces[BlackPawn], board.enPessant.value(), board.occupation[Both]);
        }
    }
}

template<Player player, MoveType type>
constexpr static inline void getCastlingMoves(ValidMoves& validMoves, const BitBoard& board, uint64_t attacks)
{
    if constexpr (type == MoveCapture || type == MoveNoisy) {
        return;
    }

    generateCastlingMoves<player>(validMoves, board, attacks);
}
}
