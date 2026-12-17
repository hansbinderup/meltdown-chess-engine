#pragma once

#include "core/bit_board.h"
#include "evaluation/generated/tuned_terms.h"
#include "utils/bit_operations.h"

#include <cstddef>

/*
 * king relative piece-square tables - updated incrementally like an NNUE accumulator
 *
 * the piece-square tables of pawns, knights, bishops, rooks and queens depend on both kings:
 *
 *   psqt<Piece>      [our king's bucket][square]     (see getKingBucket)
 *   theirKing<Piece> [their king's bucket][square]   (see getTheirKingBucket)
 *
 * the sum of these tables only changes when a piece moves, so it is kept in the board and updated in
 * make move (see BitBoard::psqt). As long as both kings stay within their buckets, a move only adds and
 * removes the moved pieces. When a king changes bucket, the whole sum is recomputed (refreshPsqt) - kings
 * rarely move, so that's cheap. The evaluation simply reads the sum.
 *
 * NOTE: the king's own table (psqtKings) is not bucketed and is scored by the evaluation as before
 */

namespace evaluation {

/* king buckets -> our pieces score differently with our king castled short, castled long or still in
 * the center. Indexed by [bucket][square] (from our perspective):
 *   0: king on rank 1-2, files a-c (castled long)
 *   1: king on rank 1-2, files d-e (not castled)
 *   2: king on rank 1-2, files f-h (castled short)
 *   3: king on rank 3 or higher (endgame / king walk) */
constexpr size_t s_kingBuckets { 4 };

/* their king's bucket -> our pieces score by where they stand relative to the king they attack (eg. pawns
 * and knights on the king's wing). Indexed by [bucket][square] (from our perspective):
 *   0: their king on files a-c, 1: files d-e, 2: files f-h */
constexpr size_t s_theirKingBuckets { 3 };

static_assert(s_terms.psqtKnights.size() == s_kingBuckets * 64, "psqt tables must have 64 squares per king bucket");
static_assert(s_terms.theirKingKnights.size() == s_theirKingBuckets * 64, "their king tables must have 64 squares per bucket");

template<Player player>
[[nodiscard]] constexpr uint8_t kingBucketFromPos(BoardPosition kingPos)
{
    const auto pos = utils::relativePosition<player>(kingPos);
    const int row = pos / 8;
    const int file = pos % 8;

    if (row >= 2) {
        return 3;
    }

    return file <= 2 ? 0 : (file <= 4 ? 1 : 2);
}

/* the file group of a king - the same from both players' perspective */
[[nodiscard]] constexpr uint8_t kingFileBucketFromPos(BoardPosition kingPos)
{
    const int file = kingPos % 8;
    return file <= 2 ? 0 : (file <= 4 ? 1 : 2);
}

template<Player player>
[[nodiscard]] constexpr uint8_t getKingBucket(const BitBoard& board)
{
    constexpr Piece ourKing = player == PlayerWhite ? WhiteKing : BlackKing;
    return board.pieces[ourKing] ? kingBucketFromPos<player>(utils::lsbToPosition(board.pieces[ourKing])) : 0;
}

template<Player player>
[[nodiscard]] constexpr uint8_t getTheirKingBucket(const BitBoard& board)
{
    constexpr Piece theirKing = player == PlayerWhite ? BlackKing : WhiteKing;
    return board.pieces[theirKing] ? kingFileBucketFromPos(utils::lsbToPosition(board.pieces[theirKing])) : 0;
}

/* index into a king bucketed piece-square table */
template<Player player>
[[nodiscard]] constexpr size_t psqtIndex(uint8_t bucket, BoardPosition pos)
{
    return bucket * 64 + utils::relativePosition<player>(pos);
}

/* score of a single piece from its owner's perspective - kings are not part of the sum */
template<Player player>
[[nodiscard]] constexpr TermScore psqtPieceScore(Piece piece, uint8_t bucket, uint8_t theirBucket, BoardPosition pos)
{
    const size_t own = psqtIndex<player>(bucket, pos);
    const size_t their = psqtIndex<player>(theirBucket, pos);
    const int colorless = player == PlayerWhite ? piece : piece - BlackPawn;

    switch (colorless) {
    case Pawn:
        return s_terms.psqtPawns[own] + s_terms.theirKingPawns[their];
    case Knight:
        return s_terms.psqtKnights[own] + s_terms.theirKingKnights[their];
    case Bishop:
        return s_terms.psqtBishops[own] + s_terms.theirKingBishops[their];
    case Rook:
        return s_terms.psqtRooks[own] + s_terms.theirKingRooks[their];
    case Queen:
        return s_terms.psqtQueens[own] + s_terms.theirKingQueens[their];
    default:
        return TermScore(0, 0);
    }
}

/* the full sum for one player - used when a king changes bucket and for new boards */
template<Player player>
[[nodiscard]] constexpr TermScore computePsqt(const BitBoard& board, uint8_t bucket, uint8_t theirBucket)
{
    constexpr auto pieces = player == PlayerWhite
        ? std::to_array<Piece>({ WhitePawn, WhiteKnight, WhiteBishop, WhiteRook, WhiteQueen })
        : std::to_array<Piece>({ BlackPawn, BlackKnight, BlackBishop, BlackRook, BlackQueen });

    TermScore score(0, 0);
    for (const auto piece : pieces) {
        utils::bitIterate(board.pieces[piece], [&](BoardPosition pos) {
            score += psqtPieceScore<player>(piece, bucket, theirBucket, pos);
        });
    }

    return score;
}

/* recomputes the buckets and the sums of both players */
constexpr void refreshPsqt(BitBoard& board)
{
    board.psqtBuckets[PlayerWhite] = getKingBucket<PlayerWhite>(board);
    board.psqtBuckets[PlayerBlack] = getKingBucket<PlayerBlack>(board);
    board.psqtTheirBuckets[PlayerWhite] = getTheirKingBucket<PlayerWhite>(board);
    board.psqtTheirBuckets[PlayerBlack] = getTheirKingBucket<PlayerBlack>(board);

    board.psqt[PlayerWhite] = computePsqt<PlayerWhite>(board, board.psqtBuckets[PlayerWhite], board.psqtTheirBuckets[PlayerWhite]);
    board.psqt[PlayerBlack] = computePsqt<PlayerBlack>(board, board.psqtBuckets[PlayerBlack], board.psqtTheirBuckets[PlayerBlack]);
}

/* refreshes the sums if a king moved to another bucket - call after a king move */
constexpr void refreshPsqtOnKingMove(BitBoard& board)
{
    if (board.psqtBuckets[PlayerWhite] != getKingBucket<PlayerWhite>(board)
        || board.psqtBuckets[PlayerBlack] != getKingBucket<PlayerBlack>(board)
        || board.psqtTheirBuckets[PlayerWhite] != getTheirKingBucket<PlayerWhite>(board)
        || board.psqtTheirBuckets[PlayerBlack] != getTheirKingBucket<PlayerBlack>(board)) {
        refreshPsqt(board);
    }
}

/* incremental updates of a single piece - with the buckets the current sum was computed with */
constexpr void addPsqtPiece(BitBoard& board, Piece piece, BoardPosition pos)
{
    if (piece < BlackPawn) {
        board.psqt[PlayerWhite] += psqtPieceScore<PlayerWhite>(piece, board.psqtBuckets[PlayerWhite], board.psqtTheirBuckets[PlayerWhite], pos);
    } else {
        board.psqt[PlayerBlack] += psqtPieceScore<PlayerBlack>(piece, board.psqtBuckets[PlayerBlack], board.psqtTheirBuckets[PlayerBlack], pos);
    }
}

constexpr void removePsqtPiece(BitBoard& board, Piece piece, BoardPosition pos)
{
    if (piece < BlackPawn) {
        board.psqt[PlayerWhite] -= psqtPieceScore<PlayerWhite>(piece, board.psqtBuckets[PlayerWhite], board.psqtTheirBuckets[PlayerWhite], pos);
    } else {
        board.psqt[PlayerBlack] -= psqtPieceScore<PlayerBlack>(piece, board.psqtBuckets[PlayerBlack], board.psqtTheirBuckets[PlayerBlack], pos);
    }
}

}
