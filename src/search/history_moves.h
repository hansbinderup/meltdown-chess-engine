
#pragma once

#include "core/bit_board.h"
#include "movegen/move_types.h"
#include <algorithm>
#include <cstdlib>

namespace search {

/* butterfly history - indexed by [player][from][to]
 * quiet moves causing a beta cutoff are rewarded and the quiet moves searched
 * before it are penalized */
class HistoryMoves {
public:
    /* scores are bounded by [-s_maxHistory, s_maxHistory] */
    static constexpr int32_t s_maxHistory { 16384 };

    int32_t get(Player player, movegen::Move move) const
    {
        return m_historyMoves[player][move.fromPos()][move.toPos()];
    }

    /* history gravity: the closer the entry is to its bound the less it is affected
     * this keeps the scores bounded while recent updates outweigh old ones */
    void update(Player player, movegen::Move move, int32_t bonus)
    {
        /* only quiet moves */
        if (move.isNoisyMove()) {
            return; // nothing to do
        }

        bonus = std::clamp(bonus, -s_maxHistory, s_maxHistory);

        int32_t& entry = m_historyMoves[player][move.fromPos()][move.toPos()];
        entry += bonus - entry * std::abs(bonus) / s_maxHistory;
    }

    inline void addNodes(movegen::Move move, uint64_t nodes)
    {
        m_historyNodes[move.fromPos()][move.toPos()] += nodes;
    }

    inline uint64_t getNodes(movegen::Move move) const
    {
        return m_historyNodes[move.fromPos()][move.toPos()];
    }

    void reset()
    {
        for (auto& playerHistory : m_historyMoves) {
            std::ranges::fill(playerHistory, HistoryMove {});
        }
    }

    void resetNodes()
    {
        std::ranges::fill(m_historyNodes, HistoryNodes {});
    }

private:
    using HistoryMove = std::array<int32_t, s_amountSquares>;
    std::array<std::array<HistoryMove, s_amountSquares>, magic_enum::enum_count<Player>()> m_historyMoves {};

    using HistoryNodes = std::array<uint64_t, s_amountSquares>;
    std::array<HistoryNodes, s_amountSquares> m_historyNodes {};
};

}
