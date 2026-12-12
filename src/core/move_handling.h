#pragma once

#include "core/attack_generation.h"
#include "core/bit_board.h"
#include "core/mask_tables.h"
#include "core/transposition.h"
#include "core/zobrist_hashing.h"
#include "movegen/move_generation.h"
#include "movegen/move_types.h"
#include "parsing/piece_parsing.h"
#include "utils/formatters.h"
#include "utils/inline.h"

#include "fmt/ranges.h"
#include "magic_enum/magic_enum.hpp"
#include <limits>

namespace core {

namespace {

MELTDOWN_ALWAYS_INLINE constexpr static inline void clearPiece(uint64_t& piece, BoardPosition pos, Piece type, uint64_t& hash)
{
    piece &= ~utils::positionToSquare(pos);
    core::hashPiece(type, pos, hash); // remove from hash
}

MELTDOWN_ALWAYS_INLINE constexpr static inline void setPiece(uint64_t& piece, BoardPosition pos, Piece type, uint64_t& hash)
{
    piece |= utils::positionToSquare(pos);
    core::hashPiece(type, pos, hash); // add to hash
}

MELTDOWN_ALWAYS_INLINE constexpr static inline void movePiece(uint64_t& piece, BoardPosition fromPos, BoardPosition toPos, Piece type, uint64_t& hash)
{
    clearPiece(piece, fromPos, type, hash);
    setPiece(piece, toPos, type, hash);
}

constexpr inline void updateCastlingRights(BitBoard& board, BoardPosition pos)
{
    board.castlingRights &= ~s_castlingRightMaskTable[pos];
}

template<Player player>
constexpr void performCastleMove(BitBoard& newBoard, movegen::Move move)
{
    constexpr Piece ownKing = player == PlayerWhite ? WhiteKing : BlackKing;
    const BoardPosition fromPos = move.fromPos();
    const BoardPosition toPos = move.toPos();

    switch (move.castleType<player>()) {
    case CastleWhiteKingSide: {
        movePiece(newBoard.pieces[WhiteKing], fromPos, toPos, WhiteKing, newBoard.hash);
        movePiece(newBoard.pieces[WhiteRook], H1, F1, WhiteRook, newBoard.hash);
    } break;

    case CastleWhiteQueenSide: {
        movePiece(newBoard.pieces[WhiteKing], fromPos, toPos, WhiteKing, newBoard.hash);
        movePiece(newBoard.pieces[WhiteRook], A1, D1, WhiteRook, newBoard.hash);
    } break;
    case CastleBlackKingSide: {
        movePiece(newBoard.pieces[BlackKing], fromPos, toPos, BlackKing, newBoard.hash);
        movePiece(newBoard.pieces[BlackRook], H8, F8, BlackRook, newBoard.hash);
    } break;
    case CastleBlackQueenSide: {
        movePiece(newBoard.pieces[BlackKing], fromPos, toPos, BlackKing, newBoard.hash);
        movePiece(newBoard.pieces[BlackRook], A8, D8, BlackRook, newBoard.hash);
    } break;
    case CastleNone:
        assert(false);
        break;
    }

    core::hashPiece(ownKing, fromPos, newBoard.kpHash);
    core::hashPiece(ownKing, toPos, newBoard.kpHash);
}

template<Player player>
constexpr void performPromotionMove(BitBoard& newBoard, movegen::Move move)
{
    constexpr bool isWhite = player == PlayerWhite;
    constexpr auto type = isWhite ? WhitePawn : BlackPawn;
    constexpr Player opponent = nextPlayer(player);

    // first clear to be promoted pawn
    uint64_t& pawns = newBoard.pieces[type];
    clearPiece(pawns, move.fromPos(), type, newBoard.hash);
    core::hashPiece(type, move.fromPos(), newBoard.kpHash);

    /* clear piece that will be taken if capture */
    if (move.isCapture()) {
        if (const auto victim = newBoard.getTargetAtSquare<player>(move.toSquare())) {
            clearPiece(newBoard.pieces[victim.value()], move.toPos(), victim.value(), newBoard.hash);

            if (utils::isPawn<opponent>(*victim)) {
                core::hashPiece(*victim, move.toPos(), newBoard.kpHash);
            }
        }
    }

    switch (move.promotionType()) {
    case PromotionNone:
        assert(false);
        return;
    case PromotionQueen: {
        constexpr auto type = isWhite ? WhiteQueen : BlackQueen;
        setPiece(newBoard.pieces[type], move.toPos(), type, newBoard.hash);
    } break;
    case PromotionKnight: {
        constexpr auto type = isWhite ? WhiteKnight : BlackKnight;
        setPiece(newBoard.pieces[type], move.toPos(), type, newBoard.hash);
    } break;
    case PromotionBishop: {
        constexpr auto type = isWhite ? WhiteBishop : BlackBishop;
        setPiece(newBoard.pieces[type], move.toPos(), type, newBoard.hash);
    } break;
    case PromotionRook: {
        constexpr auto type = isWhite ? WhiteRook : BlackRook;
        setPiece(newBoard.pieces[type], move.toPos(), type, newBoard.hash);
    } break;
    }
}

}

template<movegen::MoveType type>
constexpr void getAllMoves(const BitBoard& board, movegen::ValidMoves& moves)
{
    if (board.player == PlayerWhite) {
        const uint64_t attacks = board.attacks[PlayerBlack];
        movegen::getKingMoves<PlayerWhite, type>(moves, board, attacks);
        movegen::getPawnMoves<PlayerWhite, type>(moves, board);
        movegen::getKnightMoves<PlayerWhite, type>(moves, board);
        movegen::getRookMoves<PlayerWhite, type>(moves, board);
        movegen::getBishopMoves<PlayerWhite, type>(moves, board);
        movegen::getQueenMoves<PlayerWhite, type>(moves, board);
        movegen::getCastlingMoves<PlayerWhite, type>(moves, board, attacks);
    } else {
        const uint64_t attacks = board.attacks[PlayerWhite];
        movegen::getKingMoves<PlayerBlack, type>(moves, board, attacks);
        movegen::getPawnMoves<PlayerBlack, type>(moves, board);
        movegen::getKnightMoves<PlayerBlack, type>(moves, board);
        movegen::getRookMoves<PlayerBlack, type>(moves, board);
        movegen::getBishopMoves<PlayerBlack, type>(moves, board);
        movegen::getQueenMoves<PlayerBlack, type>(moves, board);
        movegen::getCastlingMoves<PlayerBlack, type>(moves, board, attacks);
    }
}

constexpr static inline bool isKingAttacked(const BitBoard& board, Player player)
{
    if (player == PlayerWhite) {
        return board.pieces[WhiteKing] & board.attacks[PlayerBlack];
    } else {
        return board.pieces[BlackKing] & board.attacks[PlayerWhite];
    }
}

constexpr static inline bool isKingAttacked(const BitBoard& board)
{
    return isKingAttacked(board, board.player);
}

template<Player player>
constexpr static inline BoardPosition enpessantCapturePosition(BoardPosition pos)
{
    if constexpr (player == PlayerWhite) {
        return intToBoardPosition(pos - 8);
    } else {
        return intToBoardPosition(pos + 8);
    }
}

template<Player player>
constexpr static inline uint64_t enpessantCaptureSquare(uint64_t square)
{
    if constexpr (player == PlayerWhite) {
        return square >> 8;
    } else {
        return square << 8;
    }
}

constexpr static inline uint64_t enpessantCaptureSquare(uint64_t square, Player player)
{
    if (player == PlayerWhite) {
        return enpessantCaptureSquare<PlayerWhite>(square);
    } else {
        return enpessantCaptureSquare<PlayerBlack>(square);
    }
}

template<Player player>
constexpr void performEnpessantMove(BitBoard& newBoard, movegen::Move move)
{
    constexpr Piece ourPawn = player == PlayerWhite ? WhitePawn : BlackPawn;
    constexpr Piece theirPawn = player == PlayerWhite ? BlackPawn : WhitePawn;

    const auto fromPos = move.fromPos();
    const auto toPos = move.toPos();
    const auto capturePos = enpessantCapturePosition<player>(toPos);

    movePiece(newBoard.pieces[ourPawn], fromPos, toPos, ourPawn, newBoard.hash);
    clearPiece(newBoard.pieces[theirPawn], capturePos, theirPawn, newBoard.hash);

    core::hashPiece(ourPawn, fromPos, newBoard.kpHash);
    core::hashPiece(ourPawn, toPos, newBoard.kpHash);
    core::hashPiece(theirPawn, capturePos, newBoard.kpHash);
}

template<Player player>
constexpr BitBoard performMove(const BitBoard& board, movegen::Move move)
{
    constexpr Player opponent = nextPlayer(player);

    BitBoard newBoard = board;

    const auto fromPos = move.fromPos();
    const auto toPos = move.toPos();
    const auto pieceType = board.getAttackerAtSquare<player>(move.fromSquare()).value();

    if (move.isCastleMove()) {
        performCastleMove<player>(newBoard, move);
    } else if (move.takeEnPessant()) {
        performEnpessantMove<player>(newBoard, move);
    } else if (move.isPromotionMove()) {
        performPromotionMove<player>(newBoard, move);
    } else {
        if (move.isCapture()) {
            if (const auto victim = board.getTargetAtSquare<player>(move.toSquare())) {
                clearPiece(newBoard.pieces[victim.value()], move.toPos(), victim.value(), newBoard.hash);

                if (utils::isPawn<opponent>(*victim)) {
                    core::hashPiece(*victim, toPos, newBoard.kpHash);
                }
            }
        }

        movePiece(newBoard.pieces[pieceType], fromPos, toPos, pieceType, newBoard.hash);

        if (utils::isPawn<player>(pieceType) || utils::isKing<player>(pieceType)) {
            core::hashPiece(pieceType, fromPos, newBoard.kpHash);
            core::hashPiece(pieceType, toPos, newBoard.kpHash);
        }
    }

    hashCastling(newBoard.castlingRights, newBoard.hash); // remove current hash
    updateCastlingRights(newBoard, fromPos);
    updateCastlingRights(newBoard, toPos);
    hashCastling(newBoard.castlingRights, newBoard.hash); // add new hash

    if (board.enPessant.has_value()) {
        newBoard.enPessant.reset();
        hashEnpessant(board.enPessant.value(), newBoard.hash);
    }

    /* only set en passant if it can actually be captured - otherwise identical positions
     * would have different hashes (missed repetitions and transpositions) */
    if (move.isDoublePush()) {
        constexpr Piece opponentPawn = player == PlayerWhite ? BlackPawn : WhitePawn;
        const auto enpessant = enpessantCapturePosition<player>(toPos);

        if (canCaptureEnpessant(player, enpessant, newBoard.pieces[opponentPawn])) {
            newBoard.enPessant = enpessant;
            hashEnpessant(enpessant, newBoard.hash);
        }
    }

    newBoard.updateOccupation();

    newBoard.attacks[PlayerWhite] = attackgen::getAllAttacks<PlayerWhite>(newBoard);
    newBoard.attacks[PlayerBlack] = attackgen::getAllAttacks<PlayerBlack>(newBoard);

    /* player making the move is black -> inc full moves */
    if constexpr (player == PlayerBlack)
        newBoard.fullMoves++;

    if (move.isCapture() || utils::isPawn<player>(pieceType))
        newBoard.halfMoves = 0;
    else
        newBoard.halfMoves++;

    newBoard.player = nextPlayer(player);
    hashPlayer(newBoard.hash);

    /* prefetch as soon as we have calculated the key/hash */
    core::TranspositionTable::prefetch(newBoard.hash);

    return newBoard;
}

// Helper: using inside loops means redundant colour checks
constexpr BitBoard performMove(const BitBoard& board, movegen::Move move)
{
    if (board.player == PlayerWhite)
        return performMove<PlayerWhite>(board, move);
    else
        return performMove<PlayerBlack>(board, move);
}

/* counts the legal moves of the position - stops counting once the limit is reached */
constexpr uint32_t countLegalMoves(const BitBoard& board, uint32_t limit = std::numeric_limits<uint32_t>::max())
{
    movegen::ValidMoves moves;
    getAllMoves<movegen::MovePseudoLegal>(board, moves);

    uint32_t legalMoves = 0;
    for (const auto move : moves) {
        if (!isKingAttacked(performMove(board, move), board.player)) {
            if (++legalMoves >= limit)
                break;
        }
    }

    return legalMoves;
}

constexpr void printPositionDebug(const BitBoard& board)
{
    fmt::println("");

    for (uint8_t row = 8; row > 0; row--) {
        fmt::print("{} ", row);

        for (uint8_t column = 0; column < 8; column++) {
            const auto pos = intToBoardPosition((row - 1) * 8 + column);
            uint64_t square = utils::positionToSquare(pos);
            auto attacker = board.getAttackerAtSquare<PlayerWhite>(square);
            if (!attacker.has_value()) {
                attacker = board.getAttackerAtSquare<PlayerBlack>(square);
            }
            fmt::print("{} ", attacker ? parsing::pieceToUnicode(*attacker) : "·");
        }

        fmt::print("\n");
    }

    fmt::print("  A B C D E F G H\n\n");

    movegen::ValidMoves moves;
    getAllMoves<movegen::MovePseudoLegal>(board, moves);

    fmt::print(
        "Player: {}\n"
        "FullMoves: {}\n"
        "HalfMoves: {}\n"
        "EnPessant: {}\n"
        "Hash: {}\n",
        board.player,
        board.fullMoves,
        board.halfMoves,
        board.enPessant ? magic_enum::enum_name(*board.enPessant) : "none",
        board.hash);

    // Print castling moves
    fmt::print("Castle: ");
    for (const auto& move : moves) {
        if (move.isCastleMove()) {
            fmt::print("{} ", move);
        }
    }

    fmt::println("\nMoves[{}]: {}\n", moves.count(), fmt::join(moves, ", "));
}

}
