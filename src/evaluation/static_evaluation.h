#pragma once

#include "core/attack_generation.h"
#include "core/bit_board.h"
#include "evaluation/kingPawnCache.h"
#include "evaluation/term_methods.h"

namespace evaluation {

/* helper macro to apply score for both sides - with correct scoring sign
 * positive for white
 * negative for black
 *
 * usage:
 *
 *    template<Player player>
 *    TermScore termFunc(arg1, arg2, ... argN);
 *
 *    APPLY_SCORE(termFunc, arg1, arg2, ... argN) */
#define APPLY_SCORE(func, ...)                   \
    {                                            \
        score += func<PlayerWhite>(__VA_ARGS__); \
        score -= func<PlayerBlack>(__VA_ARGS__); \
    }

/* game phase based on the remaining pieces
 * NOTE: promotions can add pieces beyond the starting material, so the phase
 * must be capped - otherwise the endgame weight would become negative */
inline uint8_t computeGamePhase(const BitBoard& board)
{
    uint8_t phase = 0;
    for (const auto piece : magic_enum::enum_values<Piece>()) {
        phase += std::popcount(board.pieces[piece]) * s_piecePhaseValues[piece];
    }

    return std::min(phase, s_middleGamePhase);
}

class StaticEvaluation {
public:
    /* computes the static evaluation for the given board position
     * value is scaled realtive to game phase resulting in a single score */
    Score get(const BitBoard& board)
    {
        TermScore score(0, 0);

        auto ctx = prepareContext(board);

        /* terms that are not using ctx */
        APPLY_SCORE(getTempoScore, board);

        /* when tuning, we should never try to use the cache - we need to always update the tracer */
#ifdef TUNING
        APPLY_SCORE(getStaticKingPawnScore, board, ctx);
#else
        score += fetchOrStoreKpCache(board, ctx);
#endif

        /* piece scores - should be computed first as they populate ctx */
        APPLY_SCORE(getKnightScore, board, ctx);
        APPLY_SCORE(getBishopScore, board, ctx);
        APPLY_SCORE(getRookScore, board, ctx);
        APPLY_SCORE(getQueenScore, board, ctx);
        APPLY_SCORE(getKingScore, board, ctx);

        /* terms that consume ctx */
        APPLY_SCORE(getKingSafetyScore, board, ctx);
        APPLY_SCORE(getPieceAttacksScore, board, ctx);
        APPLY_SCORE(getPawnPushThreatScore, board, ctx);
        APPLY_SCORE(getPassedPawnsScore, board, ctx);

        /* must be applied last as it depends on the eg score of all other terms */
        score += getComplexityScore(board, score);

        const uint8_t phase = computeGamePhase(board);

        const uint8_t scaleFactor = computeEgScaleFactor(board, score);
#ifdef TUNING
        /* the tuner needs the exact scaling of the eg score to mirror this evaluation */
        m_lastScaleFactor = scaleFactor;
#endif
        const Score phasedScore = score.phaseScore(phase, scaleFactor);

        /* scale towards a draw as we approach the fifty move rule - helps making progress
         * when winning and recognizing shuffling positions as drawish */
        const Score evaluation = phasedScore * (200 - std::min<int>(board.halfMoves, 100)) / 200;

        return board.player == PlayerWhite ? evaluation : -evaluation;
    }

    inline Score getDrawScore(const BitBoard& board, uint64_t nodes, uint8_t ply) const
    {
        /* https://web.archive.org/web/20070707023203/www.brucemo.com/compchess/programming/contempt.htm
         * add contempt factor: helps with drawing against weaker opponents - continue playing even if drawn
         * in the early stages of the game */
        constexpr evaluation::TermScore contemptFactor(-50, 0);

        /* NOTE: the phase must be computed from the drawn position - draws are detected
         * before evaluating, so the phase of the last evaluation belongs to another position */
        const Score score = contemptFactor.phaseScore(computeGamePhase(board)) + (nodes & 2);

        /* we need to apply the correct sign to the score based on whose turn it is */
        return ply % 2 == 0 ? score : -score;
    }

#ifdef TUNING
    /* eg scale factor applied by the latest call to get() */
    uint8_t getLastScaleFactor() const
    {
        return m_lastScaleFactor;
    }
#endif

private:
    TermContext prepareContext(const BitBoard& board) const
    {
        const uint64_t occupancy = board.occupation[Both];
        const BoardPosition whiteKingPos = utils::lsbToPosition(board.pieces[WhiteKing]);
        const BoardPosition blackKingPos = utils::lsbToPosition(board.pieces[BlackKing]);

        auto ctx = TermContext {
            .pawnAttacks { attackgen::getPawnAttacks<PlayerWhite>(board), attackgen::getPawnAttacks<PlayerBlack>(board) },
            .kingZone { attackgen::getKingAttacks<PlayerWhite>(board), attackgen::getKingAttacks<PlayerBlack>(board) },
            .kingDiagonals { movegen::getBishopMoves(whiteKingPos, occupancy), movegen::getBishopMoves(blackKingPos, occupancy) },
            .kingLines { movegen::getRookMoves(whiteKingPos, occupancy), movegen::getRookMoves(blackKingPos, occupancy) },
            .kingZoneAttacksByPiece {},
            .kingZoneAttackersByPiece {},
            .pieceAttacks {},
            .threats { 0, 0 },
            .attacked { 0, 0 },
            .attackedTwice { 0, 0 },
            .attackedByLesser { 0, 0 },
            .passedPawns { 0, 0 },
            .mobilityArea { 0, 0 },
        };

        ctx.mobilityArea[PlayerWhite] = getMobilityArea<PlayerWhite>(board, ctx.pawnAttacks[PlayerBlack]);
        ctx.mobilityArea[PlayerBlack] = getMobilityArea<PlayerBlack>(board, ctx.pawnAttacks[PlayerWhite]);

        ctx.kingZoneAttacksByPiece[PlayerWhite][Pawn] = std::popcount(ctx.kingZone[PlayerBlack] & ctx.pawnAttacks[PlayerWhite]);
        ctx.kingZoneAttacksByPiece[PlayerBlack][Pawn] = std::popcount(ctx.kingZone[PlayerWhite] & ctx.pawnAttacks[PlayerBlack]);

        ctx.pieceAttacks[PlayerWhite][Pawn] = ctx.pawnAttacks[PlayerWhite];
        ctx.pieceAttacks[PlayerBlack][Pawn] = ctx.pawnAttacks[PlayerBlack];

        ctx.threats[PlayerWhite] |= ctx.pawnAttacks[PlayerWhite];
        ctx.threats[PlayerBlack] |= ctx.pawnAttacks[PlayerBlack];

        /* pawn and king attacks are already full attack masks (including defended pieces) */
        ctx.attacked[PlayerWhite] = ctx.pawnAttacks[PlayerWhite] | ctx.kingZone[PlayerWhite];
        ctx.attacked[PlayerBlack] = ctx.pawnAttacks[PlayerBlack] | ctx.kingZone[PlayerBlack];

        /* squares attacked by two pawns or by a pawn and the king */
        ctx.attackedTwice[PlayerWhite] = attackgen::getPawnDoubleAttacks<PlayerWhite>(board) | (ctx.pawnAttacks[PlayerWhite] & ctx.kingZone[PlayerWhite]);
        ctx.attackedTwice[PlayerBlack] = attackgen::getPawnDoubleAttacks<PlayerBlack>(board) | (ctx.pawnAttacks[PlayerBlack] & ctx.kingZone[PlayerBlack]);

        ctx.attackedByLesser[PlayerWhite] = ctx.pawnAttacks[PlayerWhite];
        ctx.attackedByLesser[PlayerBlack] = ctx.pawnAttacks[PlayerBlack];

        return ctx;
    }

    TermScore fetchOrStoreKpCache(const BitBoard& board, TermContext& ctx)
    {
        TermScore score(0, 0);

        const auto kpProbe = m_kpCache.probe(board.kpHash);
        if (kpProbe.has_value()) {
            score += kpProbe->score;
            ctx.passedPawns = kpProbe->passedPawns;
        } else {
            APPLY_SCORE(getStaticKingPawnScore, board, ctx);
            m_kpCache.write(KingPawnEntry { .key = board.kpHash, .score = score, .passedPawns = ctx.passedPawns });
        }

        return score;
    }

public:
    /* scale factor of the eg score - scales drawish material towards a draw
     * the strong side is the side the eg score is in favor of
     * mostly borrowed from Ethereal */
    static uint8_t computeEgScaleFactor(const BitBoard& board, TermScore score)
    {
        const uint64_t pawns = board.pieces[WhitePawn] | board.pieces[BlackPawn];
        const uint64_t knights = board.pieces[WhiteKnight] | board.pieces[BlackKnight];
        const uint64_t bishops = board.pieces[WhiteBishop] | board.pieces[BlackBishop];
        const uint64_t rooks = board.pieces[WhiteRook] | board.pieces[BlackRook];
        const uint64_t queens = board.pieces[WhiteQueen] | board.pieces[BlackQueen];
        const uint64_t minors = knights | bishops;
        const uint64_t minorsAndRooks = minors | rooks;

        const uint64_t weakSide = score.eg() < 0 ? board.occupation[PlayerWhite] : board.occupation[PlayerBlack];
        const uint64_t strongSide = score.eg() < 0 ? board.occupation[PlayerBlack] : board.occupation[PlayerWhite];

        /* each pawn for the strong side adds a bonus, but is capped at Normal
         * → the more pawns the strong side has, the closer we treat the position as "Normal" */
        const uint8_t defaultScale = std::min<uint8_t>(ScaleFactor::Normal,
            ScaleFactor::BaseScale + std::popcount(pawns & strongSide) * ScaleFactor::PawnBonus);

        /* single color bishop scalings */
        if (std::popcount(board.pieces[WhiteBishop]) == 1
            && std::popcount(board.pieces[BlackBishop]) == 1
            && std::popcount(bishops & s_lightSquares) == 1) {

            /* SCB + knight endgame */
            if (!(rooks | queens)
                && std::popcount(board.pieces[WhiteKnight]) == 1
                && std::popcount(board.pieces[BlackKnight]) == 1) {
                return ScaleFactor::ScbOneKnight;
            }

            /* SCB + rook endgame */
            if (!(knights | queens)
                && std::popcount(board.pieces[WhiteRook]) == 1
                && std::popcount(board.pieces[BlackRook]) == 1) {
                return ScaleFactor::ScbOneRook;
            }

            /* SCB endgame */
            if (!(knights | rooks | queens)) {
                return ScaleFactor::ScbBishopsOnly;
            }

            /* SCB with more pieces - still drawish, but less so the more material the strong side has
             * every piece (including pawns and the king) of the strong side adds a bonus */
            return std::min<uint8_t>(defaultScale,
                ScaleFactor::ScbBase + std::popcount(strongSide) * ScaleFactor::ScbPieceBonus);
        }

        /* lone queen vs multiple minor/rook pieces → queen is often not strong
         * enough to fully convert → scale down evaluation */
        if (std::popcount(queens) == 1
            && (queens & strongSide)
            && std::popcount(minorsAndRooks) > 1
            && minorsAndRooks == (weakSide & minorsAndRooks)) {
            return ScaleFactor::LoneQueen;
        }

        /* strong side has only a single minor piece (knight or bishop) with the king
         * → insufficient material to win → scale to draw */
        if ((strongSide & minors) && std::popcount(strongSide) == 2) {
            return ScaleFactor::Draw;
        }

        /* two knights can't force mate against a lone king */
        if (std::popcount(strongSide & knights) == 2 && std::popcount(strongSide) == 3 && std::popcount(weakSide) == 1) {
            return ScaleFactor::Draw;
        }

        /* strong side has no pawns and is at most a minor piece ahead, eg. rook vs minor or rook + minor vs rook
         * → usually hard or impossible to win */
        if (!(strongSide & pawns)) {
            const int strongMaterial = nonPawnMaterial(board, strongSide);
            const int weakMaterial = nonPawnMaterial(board, weakSide);

            if (strongMaterial - weakMaterial <= s_minorMaterial) {
                return weakMaterial <= s_minorMaterial ? ScaleFactor::NoPawnsMinorLead : ScaleFactor::NoPawnsSmallLead;
            }
        }

        /* rook endgame where the strong side is at most a pawn up and has all its pawns on one flank
         * and the weak king is next to its own pawns → usually drawn */
        if (!(knights | bishops | queens)
            && std::popcount(board.pieces[WhiteRook]) == 1
            && std::popcount(board.pieces[BlackRook]) == 1
            && std::popcount(strongSide & pawns) - std::popcount(weakSide & pawns) <= 1
            && static_cast<bool>(strongSide & pawns & s_queenSideMask) != static_cast<bool>(strongSide & pawns & s_kingSideMask)) {
            const uint64_t weakKing = weakSide & (board.pieces[WhiteKing] | board.pieces[BlackKing]);
            const uint64_t weakKingZone = movegen::getKingMoves(utils::lsbToPosition(weakKing));

            if (weakKingZone & weakSide & pawns) {
                return ScaleFactor::RookOneFlank;
            }
        }

        /* pure pawn ending (no queens, at most one minor/rook per side)
         * if the strong side leads by more than two pawns → scale toward
         * decisive win (pawn majority is usually sufficient) */
        if (!queens
            && std::popcount(minorsAndRooks & board.occupation[PlayerWhite]) < 2
            && std::popcount(minorsAndRooks & board.occupation[PlayerBlack]) < 2
            && (std::popcount(strongSide & pawns) - std::popcount(weakSide & pawns)) > 2) {
            return ScaleFactor::LargePawnAdv;
        }

        return defaultScale;
    }

private:
    /* non pawn material of the given pieces in pawn units */
    static inline int nonPawnMaterial(const BitBoard& board, uint64_t pieces)
    {
        const uint64_t minors = board.pieces[WhiteKnight] | board.pieces[BlackKnight] | board.pieces[WhiteBishop] | board.pieces[BlackBishop];
        const uint64_t rooks = board.pieces[WhiteRook] | board.pieces[BlackRook];
        const uint64_t queens = board.pieces[WhiteQueen] | board.pieces[BlackQueen];

        return std::popcount(pieces & minors) * s_minorMaterial
            + std::popcount(pieces & rooks) * s_rookMaterial
            + std::popcount(pieces & queens) * s_queenMaterial;
    }

    static constexpr int s_minorMaterial { 3 };
    static constexpr int s_rookMaterial { 5 };
    static constexpr int s_queenMaterial { 9 };

    KingPawnCache m_kpCache {};

#ifdef TUNING
    uint8_t m_lastScaleFactor { ScaleFactor::Normal };
#endif
};

}
