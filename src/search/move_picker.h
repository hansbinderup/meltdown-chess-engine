#pragma once

#include "core/bit_board.h"
#include "core/move_handling.h"

#include "evaluation/see_swap.h"
#include "movegen/move_types.h"

#include "search/search_tables.h"
#include "syzygy/syzygy.h"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace search {

enum KillerMoveType {
    First,
    Second,
};

enum MovePickerOffsets : int32_t {
    KillerMoveFirst = 100003,
    KillerMoveSecond = 100002,
    CounterMove = 100001,
    BadPromotions = -10000,
};

enum PickerPhase {
    GenerateSyzygyMoves,
    Syzygy,
    GenerateMoves,
    TtMove,
    GenerateNoisyScores,
    NoisyGood,
    GenerateQuietScores,
    QuietMove,
    NoisyBad,
    Done,
};

template<movegen::MoveType moveType>
class MovePicker {
public:
    MovePicker(SearchTables& searchTables, uint8_t ply, PickerPhase phase, std::optional<movegen::Move> ttMove = std::nullopt, std::optional<movegen::Move> prevMove = std::nullopt, ContinuationEntries continuationEntries = {})
        : m_searchTables(searchTables)
        , m_ply(ply)
        , m_phase(phase)
        , m_ttMove(ttMove)
        , m_prevMove(prevMove)
        , m_continuationEntries(continuationEntries)
    {
        if constexpr (moveType == movegen::MoveCapture || moveType == movegen::MoveNoisy) {
            m_skipQuiets = true;

            if (m_ttMove && !m_ttMove->isCapture())
                m_ttMove.reset();
        }
    }

    inline PickerPhase getPhase() const
    {
        return m_phase;
    }

    /* if enabled -> will skip quiets and bad promotions -> moves that are expected
     * to not be "super good" */
    inline void setSkipQuiets(bool enabled)
    {
        m_skipQuiets = enabled;
    }

    inline bool getSkipQuiets() const
    {
        return m_skipQuiets;
    }

    template<Player player> constexpr std::optional<movegen::Move> pickNextMove(const BitBoard& board)
    {
        switch (m_phase) {
        case GenerateSyzygyMoves: {
            const bool syzygyActive = syzygy::generateSyzygyMoves(board, m_moves);

            if (syzygyActive) {
                m_phase = PickerPhase::Syzygy;
            } else {
                m_phase = PickerPhase::GenerateMoves;
            }

            return pickNextMove<player>(board);
        }

        case Syzygy: {

            if (const auto pickedMove = pickSyzygyMove())
                return pickedMove;

            m_phase = PickerPhase::Done;

            return pickNextMove<player>(board);
        }

        case GenerateMoves: {
            core::getAllMoves<moveType>(board, m_moves);
            partitionMoves();

            /* only clear the scores in use - clearing the full array for every node is expensive */
            std::fill_n(m_scores.begin(), m_quietEnd, 0);

            m_phase = PickerPhase::TtMove;

            return pickNextMove<player>(board);
        }

        case TtMove: {
            if (const auto pickedMove = pickTtMove())
                return pickedMove;

            m_phase = PickerPhase::GenerateNoisyScores;

            return pickNextMove<player>(board);
        }

        case GenerateNoisyScores: {
            generateNoisyScores(board);

            m_phase = PickerPhase::NoisyGood;

            return pickNextMove<player>(board);
        }

        case NoisyGood: {
            if (const auto pickedMove = pickNoisyMove<true>())
                return pickedMove;

            /* when running qsearch we don't want to search bad noisy - so just go straight to done */
            if constexpr (moveType == movegen::MoveNoisy || moveType == movegen::MoveCapture) {
                m_phase = PickerPhase::Done;
            } else {
                m_phase = PickerPhase::GenerateQuietScores;
            }

            return pickNextMove<player>(board);
        }

        case GenerateQuietScores: {
            if (m_skipQuiets) {
                m_phase = PickerPhase::NoisyBad;
                return pickNextMove<player>(board);
            }

            generateQuietScores<player>(board);

            m_phase = PickerPhase::QuietMove;

            return pickNextMove<player>(board);
        }

        case QuietMove: {
            if (!m_skipQuiets) {
                if (const auto pickedMove = pickQuietMove())
                    return pickedMove;
            }

            m_phase = PickerPhase::NoisyBad;

            return pickNextMove<player>(board);
        }

        case NoisyBad: {
            if (const auto pickedMove = pickNoisyMove<false>())
                return pickedMove;

            m_phase = PickerPhase::Done;

            return pickNextMove<player>(board);
        }

        case Done:
            break;
        }

        return std::nullopt;
    }

    // Helper: calling inside loops will mean redundant colour checks
    constexpr std::optional<movegen::Move> pickNextMove(const BitBoard& board)
    {
        if (board.player == PlayerWhite) {
            return pickNextMove<PlayerWhite>(board);
        } else {
            return pickNextMove<PlayerBlack>(board);
        }
    }

private:
    /* split the generated moves in noisy and quiet moves:
     * [0, m_noisyEnd) -> noisy moves, [m_quietBegin, m_quietEnd) -> quiet moves
     * each phase then only has to scan the moves relevant for that phase */
    inline void partitionMoves()
    {
        const uint16_t count = m_moves.count();

        uint16_t noisyCount = 0;
        for (uint16_t i = 0; i < count; i++) {
            if (m_moves[i].isNoisyMove()) {
                std::swap(m_moves[i], m_moves[noisyCount]);
                noisyCount++;
            }
        }

        m_noisyEnd = noisyCount;
        m_quietBegin = noisyCount;
        m_quietEnd = count;
    }

    /* pick the move at pos and fill the gap with the last unpicked move of the same range */
    inline movegen::Move pickMove(uint16_t pos, uint16_t& end)
    {
        const auto pickedMove = m_moves[pos];

        m_moves[pos] = m_moves[end - 1];
        m_scores[pos] = m_scores[end - 1];

        end--;

        return pickedMove;
    }

    // Syzygy moves are already sorted: return first, then second, third etc
    constexpr std::optional<movegen::Move> pickSyzygyMove()
    {
        if (m_syzygyHead == m_moves.count())
            return std::nullopt;

        auto pickedMove = m_moves[m_syzygyHead];

        m_syzygyHead++;

        return pickedMove;
    }

    constexpr std::optional<movegen::Move> pickTtMove()
    {
        if (!m_ttMove.has_value())
            return std::nullopt;

        const auto ttMove = *m_ttMove;
        m_ttMove.reset();

        if (ttMove.isNoisyMove()) {
            for (uint16_t i = 0; i < m_noisyEnd; i++) {
                if (m_moves[i] == ttMove)
                    return pickMove(i, m_noisyEnd);
            }
        } else {
            for (uint16_t i = m_quietBegin; i < m_quietEnd; i++) {
                if (m_moves[i] == ttMove)
                    return pickMove(i, m_quietEnd);
            }
        }

        return std::nullopt;
    }

    void generateNoisyScores(const BitBoard& board)
    {
        for (uint16_t i = 0; i < m_noisyEnd; i++) {
            /* captures with a strong history are tried as good captures even if they lose a bit of material */
            if (m_moves[i].isCapture()) {
                m_scores[i] = evaluation::SeeSwap::getCaptureScore(board, m_moves[i])
                    + m_searchTables.getCaptureHistory(board, m_moves[i]) / spsa::captHistOrderDivisor;
            } else if (m_moves[i].promotionType() == PromotionQueen) {
                m_scores[i] = spsa::seeQueenValue
                    + m_searchTables.getCaptureHistory(board, m_moves[i]) / spsa::captHistOrderDivisor;
            } else if (m_moves[i].isPromotionMove()) {
                m_scores[i] = MovePickerOffsets::BadPromotions;
            }
        }
    }

    template<bool isGood>
    constexpr std::optional<movegen::Move> pickNoisyMove()
    {
        int32_t bestScore = std::numeric_limits<int32_t>::min();
        std::optional<uint16_t> bestMoveIndex {};

        for (uint16_t i = 0; i < m_noisyEnd; i++) {
            const int32_t score = m_scores[i];

            if constexpr (isGood) {
                if (score < 0) {
                    continue;
                }
            } else {
                /* if we're already pruning potentially bad moves then there's no reason to
                 * pick a bad promotion - just skip it! */
                if (m_skipQuiets && score == BadPromotions) {
                    continue;
                }
            }

            if (score > bestScore) {
                bestScore = score;
                bestMoveIndex = i;
            }
        }

        return bestMoveIndex ? std::make_optional(pickMove(bestMoveIndex.value(), m_noisyEnd)) : std::nullopt;
    }

    // TODO template over bool hasCounter, to avoid redundant check?
    template<Player player>
    void generateQuietScores(const BitBoard& board)
    {
        const auto killerMoves = m_searchTables.getKillerMove(m_ply);
        const std::optional<movegen::Move> counterMove = m_prevMove
            ? std::make_optional(m_searchTables.getCounterMove(m_prevMove.value()))
            : std::nullopt;

        const auto& pawnEntry = m_searchTables.getPawnHistoryEntry(board);

        for (uint16_t i = m_quietBegin; i < m_quietEnd; i++) {
            if (m_moves[i] == killerMoves.first) {
                m_scores[i] = MovePickerOffsets::KillerMoveFirst;
            } else if (m_moves[i] == killerMoves.second) {
                m_scores[i] = MovePickerOffsets::KillerMoveSecond;
            } else if (counterMove && m_moves[i] == *counterMove) {
                m_scores[i] = MovePickerOffsets::CounterMove;
            } else {
                const auto piece = board.getAttackerAtSquare<player>(m_moves[i].fromSquare()).value();
                m_scores[i] = m_searchTables.getHistoryMove(board, m_moves[i])
                    + getContinuationScore(m_continuationEntries, piece, m_moves[i].toPos())
                    + pawnEntry[piece][m_moves[i].toPos()];
            }
        }
    }

    constexpr std::optional<movegen::Move> pickQuietMove()
    {
        int32_t bestScore = std::numeric_limits<int32_t>::min();
        std::optional<uint16_t> bestMoveIndex {};

        for (uint16_t i = m_quietBegin; i < m_quietEnd; i++) {
            const int32_t score = m_scores[i];

            if (score > bestScore) {
                bestScore = score;
                bestMoveIndex = i;
            }
        }

        return bestMoveIndex ? std::make_optional(pickMove(bestMoveIndex.value(), m_quietEnd)) : std::nullopt;
    }

    SearchTables& m_searchTables;

    uint8_t m_ply {};
    PickerPhase m_phase { PickerPhase::TtMove };
    std::optional<movegen::Move> m_ttMove { std::nullopt };
    std::optional<movegen::Move> m_prevMove { std::nullopt };
    ContinuationEntries m_continuationEntries {};
    bool m_skipQuiets { false };

    movegen::ValidMoves m_moves {};
    /* NOTE: only the scores of the generated moves are initialized - see GenerateMoves */
    std::array<int32_t, s_maxMoves> m_scores;
    /* Non-syzygy: unpicked noisy moves in [0, m_noisyEnd) and unpicked quiet moves in [m_quietBegin, m_quietEnd)
     * a picked move is replaced by the last unpicked move of its range - see pickMove */
    uint16_t m_noisyEnd {};
    uint16_t m_quietBegin {};
    uint16_t m_quietEnd {};
    /* Syzygy: pick at exactly m_head, advance m_head */
    uint16_t m_syzygyHead {};
};
}
