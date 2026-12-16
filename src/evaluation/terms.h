#pragma once

#include "evaluation/term_score.h"

namespace evaluation {

template<size_t T>
using WeightTable = std::array<TermScore, T>;

#define TERM_LIST(TERM)                 \
    TERM(tempoScore, 1)                 \
    TERM(pieceValues, 6)                \
    TERM(doublePawnPenalty, 1)          \
    TERM(isolatedPawnPenalty, 1)        \
    TERM(protectedPawnScore, 8)         \
    TERM(passedPawnBonus, 8)            \
    TERM(freePassedPawnBonus, 8)        \
    TERM(protectedPassedPawnBonus, 8)   \
    TERM(passersOurKingDistance, 64)    \
    TERM(passersTheirKingDistance, 64)  \
    TERM(passerCandidateDefended, 8)    \
    TERM(passerCandidateUndefended, 8)  \
    TERM(pawnSquareRuleBonus, 1)        \
    TERM(kingShelter, 128)              \
    TERM(kingStorm, 64)                 \
    TERM(pawnPhalanxScore, 1)           \
    TERM(rookFileBonus, 2)              \
    TERM(rook7thRankBonus, 1)           \
    TERM(queenFileBonus, 2)             \
    TERM(knightMobilityScore, 9)        \
    TERM(knightOutpostScore, 4)         \
    TERM(knightShelterBonus, 1)         \
    TERM(knightClosedness, 9)           \
    TERM(bishopMobilityScore, 14)       \
    TERM(bishopOutpostScore, 4)         \
    TERM(bishopShelterBonus, 1)         \
    TERM(badBishopScore, 9)             \
    TERM(bishopLongDiagScore, 1)        \
    TERM(rookMobilityScore, 15)         \
    TERM(rookClosedness, 9)             \
    TERM(queenMobilityScore, 28)        \
    TERM(queenDiscoveredAttackScore, 1) \
    TERM(kingVirtualMobilityScore, 28)  \
    TERM(kingAttackPawn, 1)             \
    TERM(bishopPairScore, 1)            \
    TERM(pawnAttacks, 5)                \
    TERM(knightAttacks, 5)              \
    TERM(bishopAttacks, 5)              \
    TERM(rookAttacks, 5)                \
    TERM(queenAttacks, 5)               \
    TERM(pawnPushThreats, 6)            \
    TERM(hangingPieces, 5)              \
    TERM(safePawnThreats, 5)            \
    TERM(kingThreats, 5)                \
    TERM(restrictedSquares, 1)          \
    TERM(backwardPawnPenalty, 2)        \
    TERM(rookBehindPassedPawn, 2)       \
    TERM(blockedPassedPawn, 8)          \
    TERM(passedPawnSafePath, 8)         \
    TERM(passedPawnConnected, 8)        \
    TERM(safetyAttackers, 5)            \
    TERM(safetyAttacks, 1)              \
    TERM(safetyWeakSquares, 1)          \
    TERM(safetySafeChecks, 5)           \
    TERM(safetyUnsafeChecks, 5)         \
    TERM(safetyNoQueen, 1)              \
    TERM(safetyOffset, 1)               \
    TERM(complexityPawns, 1)            \
    TERM(complexityPawnFlanks, 1)       \
    TERM(complexityPawnEndgame, 1)      \
    TERM(complexityOffset, 1)           \
    TERM(psqtPawns, 256)                \
    TERM(psqtKnights, 256)              \
    TERM(psqtBishops, 256)              \
    TERM(psqtRooks, 256)                \
    TERM(psqtQueens, 256)               \
    TERM(psqtKings, 64)                 \
    TERM(theirKingPawns, 192)           \
    TERM(theirKingKnights, 192)         \
    TERM(theirKingBishops, 192)         \
    TERM(theirKingRooks, 192)           \
    TERM(theirKingQueens, 192)

#define WEIGHT(name, size) \
    WeightTable<size> name;

/* NOTE: terms prefixed with 'safety' are not added to the score directly
 * they are summed to a king danger score which is then applied non-linearly (see getKingSafetyScore)
 * terms prefixed with 'complexity' are summed to an eg adjustment (see getComplexityScore) - only their eg values are used */
struct Terms {
    TERM_LIST(WEIGHT)
};

}
