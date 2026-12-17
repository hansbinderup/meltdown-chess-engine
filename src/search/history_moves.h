
#pragma once

#include "core/bit_board.h"
#include "movegen/move_types.h"
#include <algorithm>
#include <cstdlib>

namespace search {

/* scores of all history tables are bounded by [-s_maxHistory, s_maxHistory] */
constexpr int32_t s_maxHistory { 16384 };

/* history gravity: the closer the entry is to its bound the less it is affected
 * this keeps the scores bounded while recent updates outweigh old ones */
template<typename T>
constexpr void applyHistoryBonus(T& entry, int32_t bonus)
{
    bonus = std::clamp(bonus, -s_maxHistory, s_maxHistory);

    const int32_t value = entry;
    entry = static_cast<T>(value + bonus - value * std::abs(bonus) / s_maxHistory);
}

/* butterfly history - indexed by [player][from threatened][to threatened][from][to]
 * quiet moves causing a beta cutoff are rewarded and the quiet moves searched
 * before it are penalized
 *
 * threats are the squares the opponent attacks: the same move is scored separately
 * depending on whether it escapes an attack and whether it moves into one */
class HistoryMoves {
public:
    int32_t get(Player player, movegen::Move move, uint64_t threats) const
    {
        return entry(player, move, threats);
    }

    void update(Player player, movegen::Move move, uint64_t threats, int32_t bonus)
    {
        /* only quiet moves */
        if (move.isNoisyMove()) {
            return; // nothing to do
        }

        applyHistoryBonus(entry(player, move, threats), bonus);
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
            for (auto& fromThreatHistory : playerHistory) {
                for (auto& toThreatHistory : fromThreatHistory) {
                    std::ranges::fill(toThreatHistory, HistoryMove {});
                }
            }
        }
    }

    void resetNodes()
    {
        std::ranges::fill(m_historyNodes, HistoryNodes {});
    }

private:
    static constexpr bool isThreatened(uint64_t threats, uint8_t pos)
    {
        return (threats >> pos) & 1;
    }

    constexpr int32_t& entry(Player player, movegen::Move move, uint64_t threats)
    {
        return m_historyMoves[player][isThreatened(threats, move.fromPos())][isThreatened(threats, move.toPos())][move.fromPos()][move.toPos()];
    }

    constexpr const int32_t& entry(Player player, movegen::Move move, uint64_t threats) const
    {
        return m_historyMoves[player][isThreatened(threats, move.fromPos())][isThreatened(threats, move.toPos())][move.fromPos()][move.toPos()];
    }

    using HistoryMove = std::array<int32_t, s_amountSquares>;
    using SquareHistory = std::array<HistoryMove, s_amountSquares>;
    using ThreatHistory = std::array<std::array<SquareHistory, 2>, 2>;
    std::array<ThreatHistory, magic_enum::enum_count<Player>()> m_historyMoves {};

    using HistoryNodes = std::array<uint64_t, s_amountSquares>;
    std::array<HistoryNodes, s_amountSquares> m_historyNodes {};
};

}
