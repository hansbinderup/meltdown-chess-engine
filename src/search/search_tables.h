#pragma once

#include "search/capture_history.h"
#include "search/continuation_history.h"
#include "search/correction_history.h"
#include "search/counter_moves.h"
#include "search/history_moves.h"
#include "search/killer_moves.h"
#include "search/pawn_history.h"
#include "search/pv_table.h"

namespace search {

class SearchTables {
public:
    inline void reset()
    {
        m_killerMoves.reset();
        m_historyMoves.reset();
        m_captureHistory.reset();
        for (auto& continuationHistory : m_continuationHistory) {
            continuationHistory.reset();
        }
        m_pawnHistory.reset();
        m_counterMoves.reset();
        m_pvTable.reset();
    }

    /* reset tables that only relate to the current search
     * the history tables are kept, as they are still relevant for the following positions
     * in the same game. history gravity ensures that old scores are outweighed over time */
    inline void resetPosition()
    {
        m_killerMoves.reset();
        m_pvTable.reset();
    }

    inline bool isPvMove(movegen::Move move, uint8_t ply) const
    {
        return m_pvTable.isPvMove(move, ply);
    }

    inline movegen::Move getBestPvMove() const
    {
        return m_pvTable.bestMove();
    }

    inline uint8_t getPvSize() const
    {
        return m_pvTable.size();
    }
    inline const PVTable& getPvTable() const
    {
        return m_pvTable;
    }

    inline movegen::Move getPonderMove() const
    {
        return m_pvTable.ponderMove();
    }

    inline void updatePvLength(uint8_t ply)
    {
        m_pvTable.updateLength(ply);
    }

    inline void updatePvTable(movegen::Move move, uint8_t ply)
    {
        m_pvTable.updateTable(move, ply);
    }

    inline void resetHistoryNodes()
    {
        m_historyMoves.resetNodes();
    }

    inline std::pair<movegen::Move, movegen::Move> getKillerMove(uint8_t ply) const
    {
        return m_killerMoves.get(ply);
    }

    inline void updateKillerMoves(movegen::Move move, uint8_t ply)
    {
        m_killerMoves.update(move, ply);
    }

    /* butterfly history score of a quiet move - the board is the position before the move */
    inline int32_t getHistoryMove(const BitBoard& board, movegen::Move move) const
    {
        return m_historyMoves.get(board.player, move, board.attacks[nextPlayer(board.player)]);
    }

    inline void addHistoryNodes(movegen::Move move, uint64_t nodes)
    {
        m_historyMoves.addNodes(move, nodes);
    }

    inline uint64_t getHistoryNodes(movegen::Move move) const
    {
        return m_historyMoves.getNodes(move);
    }

    /* continuation history entry for a previous move - plyOffset is how many plies back the move was made (1 or 2) */
    inline PieceToHistory& getContinuationEntry(uint8_t plyOffset, Piece prevPiece, uint8_t prevTo)
    {
        return m_continuationHistory[plyOffset - 1].getEntry(prevPiece, prevTo);
    }

    /* pawn history entry for the pawn structure of the board - indexed by [piece][to] */
    inline PieceToHistory& getPawnHistoryEntry(const BitBoard& board)
    {
        return m_pawnHistory.getEntry(board);
    }

    inline const PieceToHistory& getPawnHistoryEntry(const BitBoard& board) const
    {
        return m_pawnHistory.getEntry(board);
    }

    inline void updateHistoryMoves(const BitBoard& board, movegen::Move move, int32_t bonus)
    {
        m_historyMoves.update(board.player, move, board.attacks[nextPlayer(board.player)], bonus);
    }

    /* capture history score of a noisy move - the board is the position before the move */
    inline int32_t getCaptureHistory(const BitBoard& board, movegen::Move move) const
    {
        const auto piece = board.getAttackerAtSquare(move.fromSquare(), board.player).value();
        return m_captureHistory.get(piece, move, CaptureHistory::capturedType(board, move));
    }

    inline void updateCaptureHistory(const BitBoard& board, movegen::Move move, int32_t bonus)
    {
        const auto piece = board.getAttackerAtSquare(move.fromSquare(), board.player).value();
        m_captureHistory.update(piece, move, CaptureHistory::capturedType(board, move), bonus);
    }

    inline movegen::Move getCounterMove(movegen::Move prevMove) const
    {
        return m_counterMoves.get(prevMove);
    }

    inline void updateCounterMoves(movegen::Move prevMove, movegen::Move counterMove)
    {
        m_counterMoves.update(prevMove, counterMove);
    }

    inline void updateCorrectionHistory(const BitBoard& board, uint8_t depth, Score score, Score eval)
    {
        m_correctionHistory.update(board, depth, score, eval);
    }

    inline Score getCorrectionHistory(const BitBoard& board)
    {
        return m_correctionHistory.getCorrection(board);
    }

private:
    PVTable m_pvTable {};

    KillerMoves m_killerMoves {};
    HistoryMoves m_historyMoves {};
    CaptureHistory m_captureHistory {};
    std::array<ContinuationHistory, s_continuationPlies> m_continuationHistory {};
    PawnHistory m_pawnHistory {};
    CounterMoves m_counterMoves {};
    CorrectionHistory m_correctionHistory {};
};
};
