#pragma once

#include "core/move_handling.h"
#include "core/time_manager.h"
#include "core/transposition.h"
#include "evaluation/static_evaluation.h"
#include "search/lmr_table.h"
#include "search/move_picker.h"
#include "search/repetition.h"
#include "search/search_tables.h"
#include "spsa/parameters.h"

#include "core/zobrist_hashing.h"
#include "movegen/move_types.h"
#include "syzygy/syzygy.h"

#include <memory>

namespace search {

struct MoveResult {
    uint64_t hash;
    BitBoard board;
};

class Searcher {

private:
    /* searchers are always shared - hide constructor and provide a factory instead */
    Searcher() = default;

public:
    static std::shared_ptr<Searcher> create()
    {
        /* std::make_shared doesn't work with default constructor not available - create manually */
        return std::shared_ptr<Searcher>(new Searcher());
    }

    void setIsPrimary(bool isPrimary)
    {
        m_isPrimary = isPrimary;
    }

    constexpr uint64_t getNodes() const
    {
        return m_nodes;
    }

    constexpr uint64_t getTbHits() const
    {
        return m_tbHits;
    }

    constexpr uint64_t getHistoryNodes(movegen::Move move)
    {
        return m_searchTables.getHistoryNodes(move);
    }

    constexpr uint8_t getSelDepth() const
    {
        return m_selDepth;
    }

    static constexpr void setSearchStopped(bool value)
    {
        s_searchStopped.store(value, std::memory_order_relaxed);
    }

    /* has the search been stopped for all searchers (eg. main search is done or uci stop) */
    static inline bool isSearchStoppedGlobally()
    {
        return s_searchStopped.load(std::memory_order_relaxed);
    }

    /* prevBestMove: best move of the previous iteration (if any) - it's always searched first */
    Score inline startSearch(uint8_t depth, const BitBoard& board, Score alpha, Score beta, movegen::Move prevBestMove = movegen::nullMove())
    {
        assert(m_stackItr == m_stack.begin());

        m_stack.front().board = board;
        m_stack.front().excludedMove = movegen::nullMove();
        m_stack.front().doubleExtensions = 0;
        m_rootDepth = depth;
        m_prevBestMove = prevBestMove;
        m_rootBestMove = movegen::nullMove();
        m_rootBestScore = s_minScore;

        return negamax<true, true>(depth, board, alpha, beta);
    }

    /* best root move of the latest search - also valid if the search was stopped,
     * as a root move only becomes the best move once it has been fully searched */
    constexpr std::optional<movegen::Move> getRootBestMove() const
    {
        return m_rootBestMove.isNull() ? std::nullopt : std::make_optional(m_rootBestMove);
    }

    constexpr Score getRootBestScore() const
    {
        return m_rootBestScore;
    }

    constexpr movegen::Move getPvMove() const
    {
        return m_searchTables.getBestPvMove();
    }

    constexpr std::optional<movegen::Move> getPonderMove() const
    {
        const auto ponderMove = m_searchTables.getPonderMove();
        return ponderMove.isNull() ? std::nullopt : std::make_optional(ponderMove);
    }

    void resetNodes()
    {
        m_stackItr = m_stack.begin();
        m_nodes = 0;
        m_tbHits = 0;
        m_selDepth = 0;
        m_searchTables.resetHistoryNodes();
    }

    void reset()
    {
        m_searchTables.reset();
        m_repetition.reset();
        resetNodes();
    }

    /* keeps the history tables - see SearchTables::resetPosition */
    void resetPosition()
    {
        m_searchTables.resetPosition();
        m_repetition.reset();
        resetNodes();
    }

    void updateRepetition(uint64_t hash)
    {
        m_repetition.add(hash);
    }

    constexpr auto& getPvTable() const
    {
        return m_searchTables.getPvTable();
    }

    constexpr void printEvaluation(const BitBoard& board, std::optional<uint8_t> depthInput = std::nullopt)
    {
        resetNodes(); /* to reset nodes etc but not tables */

        uint8_t depth = depthInput.value_or(5);

        fmt::println("");

        movegen::ValidMoves captures;
        core::getAllMoves<movegen::MoveCapture>(board, captures);

        MovePicker<movegen::MoveCapture> capturePicker { m_searchTables, m_ply, PickerPhase::GenerateMoves };

        if (captures.count()) {
            fmt::print("Captures[{}]: ", captures.count());

            while (const auto& moveOpt = capturePicker.pickNextMove(board)) {
                const auto move = moveOpt.value();
                fmt::print("{}   ", move);
            }
            fmt::print("\n\n");
        }

        TimeManager::startInfinite();

        movegen::ValidMoves moves;
        core::getAllMoves<movegen::MovePseudoLegal>(board, moves);

        m_stack.front().excludedMove = movegen::nullMove();
        m_stack.front().doubleExtensions = 0;
        m_rootDepth = depth;
        const Score score = negamax<true, true>(depth, board);

        TimeManager::stop();

        fmt::println("Move evaluations [{}]:", depth);

        MovePicker<movegen::MovePseudoLegal> allMovesPicker { m_searchTables, m_ply, PickerPhase::GenerateMoves };

        while (const auto& moveOpt = allMovesPicker.pickNextMove(board)) {
            const auto move = moveOpt.value();

            fmt::println("  {}", move);
        }

        fmt::println("\nTotal nodes:     {}\n"
                     "Search score:    {}\n"
                     "PV-line:         {}\n"
                     "Static eval:     {}\n",
            m_nodes, score, fmt::join(m_searchTables.getPvTable(), " "), m_staticEval.get(board));
    }

    template<bool isPv, bool isRoot = false>
    constexpr Score negamax(uint8_t depth, const BitBoard& board, Score alpha = s_minScore, Score beta = s_maxScore, bool cutNode = false, bool nullSearch = false)
    {
        m_searchTables.updatePvLength(m_ply);

        if constexpr (!isRoot) {
            const auto drawScore = checkForDraw(board);
            if (drawScore.has_value()) {
                return drawScore.value();
            }
        }

        /* singular extension search - the excluded move is skipped, so the result is not
         * a full search of the position (no tt cutoffs, static pruning or tt writes) */
        const movegen::Move excludedMove = m_stackItr->excludedMove;
        const bool isSingularSearch = !excludedMove.isNull();

        const auto ttProbe = core::TranspositionTable::probe(m_stackItr->board.hash);
        if constexpr (!isPv && !isRoot) {
            if (ttProbe.has_value() && !isSingularSearch) {
                const auto testResult = core::testEntry(*ttProbe, m_ply, depth, alpha, beta);
                if (testResult.has_value()) {
                    return testResult.value();
                }
            }
        }

        // Engine is not designed to search deeper than this! Make sure to stop before it's too late
        if (m_ply >= s_maxSearchDepth) {
            return m_staticEval.get(board);
        }

        const bool isChecked = core::isKingAttacked(board);
        if (isChecked) {
            /* Dangerous position - increase search depth
             * NOTE: there's rarely many legal moves in this position
             * so it's quite cheap to extend the search a bit */
            depth++;
        }

        if (depth == 0) {
            return quiesence<isPv>(board, alpha, beta);
        }

        m_nodes++;

        /* is the position part of the current or a previous PV line? */
        const bool ttPv = isPv || (ttProbe.has_value() && ttProbe->info.pv());

        Score correction = 0;
        if (isChecked) {
            /* evaluation terms are not considering king being attacked */
            m_stackItr->eval = -s_mateValue + m_ply;
        } else {
            correction = m_searchTables.getCorrectionHistory(board);
            /* update current stack with the static evaluation */
            m_stackItr->eval = fetchOrStoreEval(board, ttProbe, ttPv) + correction;
        }

        /* improving heuristics -> have the position improved since our last position? */
        const bool isImproving = isPositionImproving(isChecked);

        /* opponent worsening -> was the opponent's last move bad for them? */
        const bool isOpponentWorsening = isOpponentPositionWorsening(isChecked);

        /* max moves searched before late move pruning skips the remaining quiet moves */
        const uint64_t lmpMaxMoves = (spsa::lmpBase + depth * depth) / (2 - isImproving);

        /* static pruning - try to prove that the position is good enough to not need
         * searching the entire branch */
        if constexpr (!isPv) {
            if (!isChecked && !isSingularSearch) {
                /* reverse futility pruning: https://www.chessprogramming.org/Reverse_Futility_Pruning
                 * the static evaluation beats beta by a margin - assume that the search would as well */
                if (depth <= spsa::rfpDepthLimit && !scoreIsMate(beta)
                    && m_stackItr->eval - spsa::rfpMargin * (depth - isImproving) + spsa::rfpWorseningMargin * isOpponentWorsening >= beta) {
                    return m_stackItr->eval;
                }

                /* null move pruning: https://www.chessprogramming.org/Null_Move_Pruning
                 * give the opponent a free move - if we still beat beta, then the position is good enough
                 * NOTE: dangerous to repeat null search on a null search - skip it here */
                if (!nullSearch && !isRoot
                    && depth >= spsa::nmpDepthLimit
                    && m_stackItr->eval >= beta
                    && !board.hasZugzwangProneMaterial()) {
                    if (const auto nullMoveScore = nullMovePruning(board, depth, beta, cutNode)) {
                        return nullMoveScore.value();
                    }
                }

                /* razoring: https://www.chessprogramming.org/Razoring
                 * the static evaluation is far below alpha - verify with a qsearch if it can be raised */
                if (depth <= spsa::razorDepthLimit && m_stackItr->eval + spsa::razorMargin * depth < alpha) {
                    const Score score = quiesence<isPv>(board, alpha, beta);
                    if (score <= alpha) {
                        return score;
                    }
                }

                /* probcut: https://www.chessprogramming.org/ProbCut
                 * a capture beating beta by a margin in a reduced search will most likely beat beta in a full search */
                if (!isRoot && depth >= spsa::probcutDepthLimit && !scoreIsMate(beta)) {
                    if (const auto probcutScore = probcut(board, depth, beta, cutNode, ttProbe, ttPv, m_stackItr->eval - correction)) {
                        return probcutScore.value();
                    }
                }
            }
        }

        auto ttMove = tryFetchTtMove(ttProbe);
        if constexpr (isRoot) {
            /* the root tt entry might have been overwritten - always search the previous best move first
             * this also ensures that a new best root move is better than the previous best move */
            if (!m_prevBestMove.isNull()) {
                ttMove = m_prevBestMove;
            }
        }

        /* internal iterative reduction (IIR)
         * the assumtion is that if no tt move was found for a given node
         * then it most not be very important - instead reduce it for now and let
         * future deeper searches explore that node (if important) */
        if (depth >= spsa::iirDepthLimit && (isPv || cutNode) && !ttMove.has_value() && !isSingularSearch) {
            depth--;
        }

        auto phase = PickerPhase::GenerateMoves;

        if (syzygy::isTableActive(board) && !isSingularSearch) {
            /* generateSyzygyMoves is not thread safe - allow primary searcher only to take this path! */
            if (isRoot && m_isPrimary) {
                phase = PickerPhase::GenerateSyzygyMoves;
            } else if (!isRoot) {
                const auto wdl = syzygy::probeWdl(board);
                if (wdl != syzygy::WdlResultFailed) {
                    m_tbHits++;
                    const auto wdlScore = syzygy::wdlToScore(wdl, m_ply);
                    const auto wdlTtFlag = syzygy::wdlToTtFlag(wdl);

                    /* similar to Transposition::testEntry - check if table will cause a cutoff and return early if so */
                    if (wdlTtFlag == core::TtExact
                        || (wdlTtFlag == core::TtAlpha && wdlScore <= alpha)
                        || (wdlTtFlag == core::TtBeta && wdlScore >= beta)) {
                        core::TranspositionTable::writeEntry(m_stackItr->board.hash, wdlScore, s_noScore, movegen::nullMove(), ttPv, depth, m_ply, wdlTtFlag);
                        return wdlScore;
                    }

                    /* syzygy already tells us the WDL outcome, but in PV nodes we continue
                     * the search to build a meaningful PV line — we still tighten alpha/beta
                     * to help guide pruning and avoid wasting effort */
                    if (isPv && wdlTtFlag == core::TtBeta) {
                        alpha = std::max(alpha, wdlScore);
                    } else if (isPv && wdlTtFlag == core::TtAlpha) {
                        beta = std::min(beta, wdlScore);
                    }
                }
            }
        }

        /* entries for the TT */
        core::TtFlag ttFlag = core::TtAlpha;
        movegen::Move bestMove {};
        Score bestScore = s_minScore;
        uint64_t movesSearched = 0;

        /* quiet moves searched so far - penalized in history if another quiet move cuts off */
        std::array<movegen::Move, s_maxQuietsTracked> quietsSearched {};
        uint8_t quietsSearchedCount = 0;

        /* noisy moves searched so far - penalized in capture history if another move cuts off */
        std::array<movegen::Move, s_maxNoisyTracked> noisySearched {};
        uint8_t noisySearchedCount = 0;
        const Score seeQuietMargin = spsa::seeQuietMargin * depth;
        const Score seeNoisyMargin = spsa::seeNoisyMargin * depth * depth;

        const auto prevMove = isRoot ? std::nullopt : std::make_optional((m_stackItr - 1)->move);
        const auto continuationEntries = getContinuationEntries();
        MovePicker<movegen::MovePseudoLegal> picker(m_searchTables, m_ply, phase, ttMove, prevMove, continuationEntries);

        while (const auto moveOpt = picker.pickNextMove(board)) {
            const auto move = moveOpt.value();

            if (move == excludedMove) {
                continue;
            }

            /* static forward pruning
             * prune entire branches at pre-frontier nodes based on static criterias */
            if constexpr (!isPv) {
                if (!isChecked && !picker.getSkipQuiets() && bestScore > s_minScore) {

                    const uint8_t lmrDepth = depth - std::min<uint8_t>(getLmrReduction(depth, movesSearched), depth);
                    const Score margin = spsa::fpBase + spsa::fpMargin * lmrDepth;

                    /* futility pruning: the static evaluation is too far below alpha for
                     * a quiet move to raise it - skip the remaining quiet moves */
                    if (lmrDepth <= spsa::fpDepthLimit && m_stackItr->eval + margin <= alpha) {
                        picker.setSkipQuiets(true);
                    }

                    /* Late move pruning: https://www.madchess.net/2020/02/08/madchess-3-0-beta-4478cb8-late-move-pruning/ */
                    if (depth <= spsa::lmpDepthLimit && movesSearched >= lmpMaxMoves) {
                        picker.setSkipQuiets(true);
                    }
                }
            }

            if constexpr (!isRoot) {
                /* skip this branch if SEE determines the static exchange results in a significant material loss */
                const bool moveHasQuietFlag = move.getFlag() == movegen::MoveFlag::Quiet;
                if (movesSearched > 0
                    && !isChecked
                    && depth <= spsa::seeDepthLimit
                    && (move.isNoisyMove() || moveHasQuietFlag)
                    && picker.getPhase() > PickerPhase::NoisyGood
                    && !scoreIsMate(bestScore)) {
                    const Score margin = moveHasQuietFlag ? -seeQuietMargin : -seeNoisyMargin;
                    if (!evaluation::SeeSwap::isGreaterThanMargin(board, move, margin)) {
                        continue;
                    }
                }
            }

            /* singular extensions: https://www.chessprogramming.org/Singular_Extensions
             * search the position without the tt move at a reduced depth - if no other move
             * comes close to the tt score, then the tt move is singular and is extended
             * NOTE: limited to twice the root depth to avoid extending lines without end */
            int8_t extension = 0;
            if constexpr (!isRoot) {
                if (ttMove.has_value()
                    && move == ttMove.value()
                    && !isSingularSearch
                    && depth >= spsa::seDepthLimit
                    && m_ply < 2 * m_rootDepth
                    && ttProbe.has_value()
                    && ttProbe->depth + spsa::seTtDepthMargin >= depth
                    && ttProbe->info.flag() != core::TtAlpha
                    && ttProbe->score != s_noScore
                    && !scoreIsMate(ttProbe->score)) {

                    const Score ttScore = ttProbe->score;
                    const Score singularBeta = ttScore - (spsa::seMargin * depth) / 16;

                    m_stackItr->excludedMove = move;
                    const Score singularScore = negamax<false>((depth - 1) / 2, board, singularBeta - 1, singularBeta, cutNode);
                    m_stackItr->excludedMove = movegen::nullMove();

                    if (isSearchStopped())
                        return s_minScore;

                    if (singularScore < singularBeta) {
                        /* no other move comes close - the tt move is singular
                         * extend more the further the other moves are behind, limited per line in non-PV nodes */
                        extension = 1;
                        if (!isPv && m_stackItr->doubleExtensions < spsa::seDoubleExtensionsLimit) {
                            if (singularScore < singularBeta - spsa::seDoubleMargin) {
                                extension = 2;
                            }
                            if (move.isQuietMove() && singularScore < singularBeta - spsa::seTripleMargin) {
                                extension = 3;
                            }
                        }
                    } else if (singularBeta >= beta) {
                        /* multi-cut: other moves also beat beta - expect a cutoff for this node */
                        return singularBeta;
                    } else if (ttScore >= beta) {
                        /* negative extension: the tt move is not singular and is expected to cut off anyway */
                        extension = -2;
                    } else if (cutNode) {
                        /* negative extension: the tt move is not singular and a cutoff is expected from another move */
                        extension = -1;
                    }
                }
            }

            if (!makeMove(board, move)) {
                continue;
            }

            m_stackItr->doubleExtensions += static_cast<uint8_t>(extension >= 2);

            /* depth of the following searches including extensions */
            const uint8_t newDepth = static_cast<uint8_t>(depth - 1 + extension);

            Score score = 0;
            const uint64_t prevNodes = m_nodes;

            if (movesSearched == 0) {
                /* no moves searched yet -> perform a full depth PV move search */
                score = -negamax<isPv>(newDepth, m_stackItr->board, -beta, -alpha, !(isPv || cutNode));
            } else {
                /* other moves we can attempt searched with a reduced zero window search
                 * if the zero window search increases alpha we increase the window size */
                int8_t reduction = 0;
                if (movesSearched >= spsa::lmrMinMoves
                    && depth >= spsa::lmrDepthLimit
                    && !move.isCapture()
                    && !move.isPromotionMove()) {

                    const bool isGivingCheck = core::isKingAttacked(m_stackItr->board);
                    reduction = getLmrReduction(depth, movesSearched);

                    reduction -= static_cast<int8_t>(isChecked); /* reduce less when checked */
                    reduction -= static_cast<int8_t>(isGivingCheck); /* reduce less when giving check */
                    reduction += static_cast<int8_t>(!isPv); /* reduce more when not pv line */
                    reduction += static_cast<int8_t>(!isImproving); /* reduce more when not improving */
                    reduction += static_cast<int8_t>(cutNode); /* reduce more when cut-node */

                    /* reduce less for moves that have performed well, more for those that haven't */
                    const int32_t history = getQuietHistory(board.player, move, m_stackItr->piece, continuationEntries);
                    reduction -= static_cast<int8_t>(history / spsa::historyLmrDivisor);

                    /* NOTE: clamp as signed - a negative reduction must become 0, not wrap around */
                    reduction = static_cast<int8_t>(std::clamp<int>(reduction, 0, newDepth));
                }

                /* first try zero window search with reduced depth (best case scenario) */
                score = -zeroWindow(newDepth - reduction, m_stackItr->board, -alpha, true);

                /* above failed high, so attempt a zero window search but with no reductions */
                if (score > alpha && reduction > 0) {
                    score = -zeroWindow(newDepth, m_stackItr->board, -alpha, !cutNode);
                }

                /* if both reduced and non-reduced zero search failed high then we're forced
                 * to do a full depth full window search
                 * this search has PV potential, so the cost is worth it! */
                if (score > alpha && score < beta) {
                    score = -negamax<isPv>(newDepth, m_stackItr->board, -beta, -alpha, !(isPv || cutNode));
                }
            }

            undoMove();

            if (isSearchStopped())
                return s_minScore;

            movesSearched++;

            if (move.isQuietMove() && quietsSearchedCount < s_maxQuietsTracked) {
                quietsSearched[quietsSearchedCount++] = move;
            } else if (move.isNoisyMove() && noisySearchedCount < s_maxNoisyTracked) {
                noisySearched[noisySearchedCount++] = move;
            }

            if (isRoot) {
                m_searchTables.addHistoryNodes(move, m_nodes - prevNodes);
            }

            if (score > bestScore) {
                bestScore = score;
            }

            if (score > alpha) {
                alpha = score;

                ttFlag = core::TtExact;
                bestMove = move;

                /* the singular extension search shares the ply of the node - keep its pv */
                if (!isSingularSearch) {
                    m_searchTables.updatePvTable(move, m_ply);
                }

                if constexpr (isRoot) {
                    m_rootBestMove = move;
                    m_rootBestScore = score;
                }
            }

            if (score >= beta) {
                bestMove = move;
                ttFlag = core::TtBeta;

                m_searchTables.updateKillerMoves(move, m_ply);

                if (move.isQuietMove()) {
                    updateQuietHistory(board, move, depth, continuationEntries, quietsSearched, quietsSearchedCount);
                }
                updateCaptureHistory(board, move, depth, noisySearched, noisySearchedCount);
                if constexpr (!isRoot) {
                    const auto prevMove = (m_stackItr - 1)->move;
                    m_searchTables.updateCounterMoves(prevMove, move);
                }

                break;
            }
        }

        if (movesSearched == 0) {
            /* the excluded move is the only legal move - it's singular, not a mate or stalemate */
            if (isSingularSearch) {
                return alpha;
            }

            if (isChecked) {
                // We want absolute negative score - but with amount of moves to the given checkmate
                // we add the ply to make checkmate in less moves a better move
                return -s_mateValue + m_ply;
            } else {
                // Stalemate - absolute neutral score
                return 0;
            }
        }

        /* update correction history only if all the following conditions are met:
         *   - the side to move is not in check  → avoids "unstable" positions
         *   - the best move is quiet            → excludes tactical/noisy positions
         *   - not an alpha cutoff               → avoids biased updates from fail-high
         *   - not a beta cutoff                 → avoids biased updates from fail-low
         *
         * this ensures only stable, meaningful positions contribute to histories */
        if (!isChecked
            && !isSingularSearch
            && bestMove.isQuietMove()
            && !(ttFlag == core::TtFlag::TtAlpha && bestScore >= m_stackItr->eval)
            && !(ttFlag == core::TtFlag::TtBeta && bestScore <= m_stackItr->eval)) {
            m_searchTables.updateCorrectionHistory(board, depth, bestScore, m_stackItr->eval);
        }

        /* a singular extension search is not a full search of the position - don't store it */
        if (!isSingularSearch) {
            core::TranspositionTable::writeEntry(m_stackItr->board.hash, bestScore, m_stackItr->eval - correction, bestMove, ttPv, depth, m_ply, ttFlag);
        }

        return bestScore;
    }

private:
    /* reward the quiet move causing a beta cutoff and penalize the quiet moves
     * searched before it, as they failed to do so */
    template<size_t size>
    inline void updateQuietHistory(const BitBoard& board, movegen::Move cutoffMove, uint8_t depth, const ContinuationEntries& continuationEntries, const std::array<movegen::Move, size>& quietsSearched, uint8_t quietsSearchedCount)
    {
        const int32_t bonus = std::min(spsa::historyBonusMargin * depth - spsa::historyBonusBase, spsa::historyBonusMax);

        const auto updateMove = [&](movegen::Move move, int32_t moveBonus) {
            m_searchTables.updateHistoryMoves(board.player, move, moveBonus);

            const auto piece = board.getAttackerAtSquare(move.fromSquare(), board.player).value();
            for (auto* entry : continuationEntries) {
                if (entry != nullptr) {
                    applyHistoryBonus((*entry)[piece][move.toPos()], moveBonus);
                }
            }
        };

        updateMove(cutoffMove, bonus);

        for (uint8_t i = 0; i < quietsSearchedCount; i++) {
            if (quietsSearched[i] != cutoffMove) {
                updateMove(quietsSearched[i], -bonus);
            }
        }
    }

    /* reward the noisy move causing a beta cutoff and penalize the noisy moves
     * searched before it - they are also penalized if a quiet move cuts off */
    template<size_t size>
    inline void updateCaptureHistory(const BitBoard& board, movegen::Move cutoffMove, uint8_t depth, const std::array<movegen::Move, size>& noisySearched, uint8_t noisySearchedCount)
    {
        const int32_t bonus = std::min(spsa::historyBonusMargin * depth - spsa::historyBonusBase, spsa::historyBonusMax);

        if (cutoffMove.isNoisyMove()) {
            m_searchTables.updateCaptureHistory(board, cutoffMove, bonus);
        }

        for (uint8_t i = 0; i < noisySearchedCount; i++) {
            if (noisySearched[i] != cutoffMove) {
                m_searchTables.updateCaptureHistory(board, noisySearched[i], -bonus);
            }
        }
    }

    /* combined history score of a quiet move - butterfly and continuation history */
    inline int32_t getQuietHistory(Player player, movegen::Move move, Piece piece, const ContinuationEntries& continuationEntries) const
    {
        return m_searchTables.getHistoryMove(player, move) + getContinuationScore(continuationEntries, piece, move.toPos());
    }

    /* continuation history entries for the moves 1 and 2 plies back
     * entries are null if the move doesn't exist (root or null move) */
    inline ContinuationEntries getContinuationEntries()
    {
        ContinuationEntries entries {};

        for (uint8_t plyOffset = 1; plyOffset <= s_continuationPlies; plyOffset++) {
            if (m_ply < plyOffset)
                break;

            const auto& prev = *(m_stackItr - plyOffset);
            if (!prev.move.isNull()) {
                entries[plyOffset - 1] = &m_searchTables.getContinuationEntry(plyOffset, prev.piece, prev.move.toPos());
            }
        }

        return entries;
    }

    inline Score zeroWindow(uint8_t depth, const BitBoard& board, Score window, bool cutNode, bool nullSearch = false)
    {
        return negamax<false>(depth, board, window - 1, window, cutNode, nullSearch);
    }

    template<bool isPv>
    constexpr Score quiesence(const BitBoard& board, Score alpha, Score beta)
    {
        m_nodes++;
        m_selDepth = std::max(m_selDepth, m_ply);

        const auto drawScore = checkForDraw(board);
        if (drawScore.has_value()) {
            return drawScore.value();
        }

        if (m_ply >= s_maxSearchDepth)
            return m_staticEval.get(board);

        const auto ttProbe = core::TranspositionTable::probe(m_stackItr->board.hash);
        const bool isChecked = core::isKingAttacked(board);
        const bool ttPv = isPv || (ttProbe.has_value() && ttProbe->info.pv());

        Score correction = 0;
        if (isChecked) {
            /* be careful to cause cutoffs when checked */
            m_stackItr->eval = -s_mateValue + m_ply;
        } else {
            correction = m_searchTables.getCorrectionHistory(board);
            /* update current stack with the static evaluation */
            m_stackItr->eval = fetchOrStoreEval(board, ttProbe, ttPv) + correction;
        }

        /* stand pat */
        if (m_stackItr->eval >= beta) {
            return m_stackItr->eval;
        }

        if (m_stackItr->eval > alpha) {
            alpha = m_stackItr->eval;
        }

        if (ttProbe.has_value()) {
            /* try to return early if we already "know the result" of the current qsearch
             * most of the time our score is based on the final qsearch, so this should give the
             * same result as searching the full line */
            const auto testResult = core::testEntry(*ttProbe, m_ply, 0, alpha, beta);
            if (testResult.has_value()) {
                return testResult.value();
            }
        }

        /* entries for the TT */
        core::TtFlag ttFlag = core::TtAlpha;
        movegen::Move bestMove = movegen::nullMove();
        Score bestScore = m_stackItr->eval;

        const auto ttMove = tryFetchTtMove(ttProbe);

        /* noisy picker auto prunes bad noisy - no need to handle it here */
        MovePicker<movegen::MoveNoisy> picker { m_searchTables, m_ply, PickerPhase::GenerateMoves, ttMove };

        while (const auto& moveOpt = picker.pickNextMove(board)) {
            const auto move = moveOpt.value();

            if (!makeMove(board, move)) {
                continue;
            }

            const Score score = -quiesence<isPv>(m_stackItr->board, -beta, -alpha);
            undoMove();

            if (isSearchStopped())
                return s_minScore;

            if (score > bestScore) {
                bestScore = score;
            }

            if (score >= beta) {
                bestMove = move;
                ttFlag = core::TtBeta;
                break;
            }

            if (score > alpha) {
                bestMove = move;
                ttFlag = core::TtExact;
                alpha = score;
            }
        }

        core::TranspositionTable::writeEntry(m_stackItr->board.hash, bestScore, m_stackItr->eval - correction, bestMove, ttPv, 0, m_ply, ttFlag);
        return bestScore;
    }

    /* search the good captures with a qsearch and then a reduced search against a raised beta
     * a capture beating the raised beta in both is expected to beat beta in a full depth search */
    std::optional<Score> probcut(const BitBoard& board, uint8_t depth, Score beta, bool cutNode, std::optional<core::TtEntryData> ttProbe, bool ttPv, Score rawEval)
    {
        const Score probcutBeta = beta + spsa::probcutMargin;
        const uint8_t probcutDepth = depth - spsa::probcutReduction;

        /* the tt already tells that a search of this depth doesn't beat the raised beta */
        if (ttProbe.has_value()
            && ttProbe->score != s_noScore
            && ttProbe->depth >= probcutDepth
            && ttProbe->score < probcutBeta) {
            return std::nullopt;
        }

        const auto ttMove = tryFetchTtMove(ttProbe);
        MovePicker<movegen::MoveNoisy> picker { m_searchTables, m_ply, PickerPhase::GenerateMoves, ttMove };

        while (const auto& moveOpt = picker.pickNextMove(board)) {
            const auto move = moveOpt.value();

            /* the capture must at least win the material missing to the raised beta */
            if (!evaluation::SeeSwap::isGreaterThanMargin(board, move, probcutBeta - m_stackItr->eval)) {
                continue;
            }

            if (!makeMove(board, move)) {
                continue;
            }

            Score score = -quiesence<false>(m_stackItr->board, -probcutBeta, -probcutBeta + 1);

            if (score >= probcutBeta) {
                score = -zeroWindow(probcutDepth - 1, m_stackItr->board, -probcutBeta + 1, !cutNode);
            }

            undoMove();

            if (isSearchStopped())
                return std::nullopt;

            if (score >= probcutBeta) {
                core::TranspositionTable::writeEntry(m_stackItr->board.hash, score, rawEval, move, ttPv, probcutDepth, m_ply, core::TtBeta);
                return score;
            }
        }

        return std::nullopt;
    }

    /*
     * null move pruning
     * https://www.chessprogramming.org/Null_Move_Pruning
     * */
    std::optional<Score> nullMovePruning(const BitBoard& board, uint8_t depth, Score beta, bool cutNode)
    {
        /* reduce more at higher depths and the more the static evaluation beats beta */
        const Score evalReduction = std::min<Score>(3, (m_stackItr->eval - beta) / spsa::nmpEvalDivisor);

        auto nullMoveBoard = board;

        /* add current position as potential repetition */
        m_repetition.add(board.hash);

        if (nullMoveBoard.enPessant.has_value())
            core::hashEnpessant(nullMoveBoard.enPessant.value(), nullMoveBoard.hash);

        core::hashPlayer(nullMoveBoard.hash);

        /* enPessant is invalid if we skip move */
        nullMoveBoard.enPessant.reset();

        /* give opponent an extra move */
        nullMoveBoard.player = nextPlayer(nullMoveBoard.player);

        /* the null move skips a stack entry - clear the moves so no
         * stale moves are used as previous moves (counter moves, continuation history) */
        (m_stackItr + 1)->move = movegen::nullMove();
        (m_stackItr + 2)->move = movegen::nullMove();
        (m_stackItr + 2)->excludedMove = movegen::nullMove();
        (m_stackItr + 2)->doubleExtensions = m_stackItr->doubleExtensions;

        m_stackItr += 2;
        m_stackItr->board = nullMoveBoard;

        m_ply += 2;

        /* perform search with reduced depth (based on reduction limit) */
        const uint8_t reduction = std::min<uint8_t>(depth, spsa::nmpReductionBase + depth / spsa::nmpReductionDivisor + evalReduction);
        Score score = -zeroWindow(depth - reduction, nullMoveBoard, -beta + 1, !cutNode, true);

        m_ply -= 2;
        m_stackItr -= 2;
        m_repetition.remove();

        if (score >= beta) {
            return beta;
        }

        return std::nullopt;
    }

    bool makeMove(const BitBoard& board, movegen::Move move)
    {
        auto newBoard = core::performMove(board, move);
        if (core::isKingAttacked(newBoard, board.player)) {
            /* invalid move */
            return false;
        }

        /* add current position as potential repetition */
        m_repetition.add(board.hash);

        /* update stack for next iteration */
        m_stackItr++;
        m_stackItr->move = move;
        m_stackItr->piece = board.getAttackerAtSquare(move.fromSquare(), board.player).value();
        m_stackItr->board = std::move(newBoard);
        m_stackItr->excludedMove = movegen::nullMove();
        m_stackItr->doubleExtensions = (m_stackItr - 1)->doubleExtensions;

        m_ply++;

        return true;
    }

    void undoMove()
    {
        m_stackItr--;
        m_repetition.remove();
        m_ply--;
    }

    /* compare the static evaluation with our previous position (2 plies back)
     * if we were checked there, its evaluation is meaningless - fall back to the position before (4 plies back) */
    inline bool isPositionImproving(bool isChecked) const
    {
        if (isChecked) {
            return false;
        }

        const auto isValidEval = [](Score eval) { return std::abs(eval) < s_mateScore; };

        if (m_ply >= 2 && isValidEval((m_stackItr - 2)->eval)) {
            return (m_stackItr - 2)->eval < m_stackItr->eval;
        }

        if (m_ply >= 4 && isValidEval((m_stackItr - 4)->eval)) {
            return (m_stackItr - 4)->eval < m_stackItr->eval;
        }

        /* no evaluation to compare with - consider the position improving */
        return true;
    }

    /* compare the static evaluation with the opponent's previous position (1 ply back)
     * the opponent is worsening if its evaluation dropped after its last move */
    inline bool isOpponentPositionWorsening(bool isChecked) const
    {
        if (isChecked || m_ply < 1) {
            return false;
        }

        /* no evaluation to compare with after a null move or if the opponent was checked */
        const auto& prev = *(m_stackItr - 1);
        if (prev.move.isNull() || std::abs(prev.eval) >= s_mateScore) {
            return false;
        }

        return m_stackItr->eval + prev.eval > 0;
    }

    /* fetch a potential TT move from a potential TT entry */
    inline std::optional<movegen::Move> tryFetchTtMove(std::optional<core::TtEntryData> entry)
    {
        if (!entry.has_value()) {
            return std::nullopt;
        }

        return entry->move.isNull() ? std::nullopt : std::make_optional(entry->move);
    }

    /* try to fetch the static evaluation from the TT entry, if any
     * otherwise compute the static evaluation based on the current board
     * position - and then try to update the TT with that evaluation  */
    inline Score fetchOrStoreEval(const BitBoard& board, std::optional<core::TtEntryData> entry, bool ttPv)
    {
        if (entry.has_value() && entry->eval != s_noScore) {
            return entry->eval;
        } else {
            const Score eval = m_staticEval.get(board);
            core::TranspositionTable::writeEntry(m_stackItr->board.hash, s_noScore, eval, movegen::nullMove(), ttPv, 0, m_ply, core::TtAlpha);
            return eval;
        }
    }

    inline bool isSearchStopped() const
    {
        if (s_searchStopped.load(std::memory_order_relaxed))
            return true;

        if (m_isPrimary) {
            if (m_nodes >= TimeManager::hardNodeLimit()) {
                TimeManager::stop();
            } else if (m_nodes % 2048 == 0) {
                TimeManager::updateTimeout();
            }
        }

        return TimeManager::hasTimedOut();
    }

    inline std::optional<Score> checkForDraw(const BitBoard& board)
    {
        const bool isDraw = board.halfMoves >= 100 || m_repetition.isRepetition(board, m_stackItr->board.hash, m_ply) || board.hasInsufficientMaterial();
        if (isDraw) {
            return m_staticEval.getDrawScore(board, m_nodes, m_ply);
        }

        return std::nullopt;
    }

    static inline uint8_t s_numSearchers {};
    static constexpr uint8_t s_maxQuietsTracked { 64 };
    static constexpr uint8_t s_maxNoisyTracked { 32 };
    static inline std::atomic_bool s_searchStopped { true };

    uint64_t m_nodes {};
    uint64_t m_tbHits {};
    uint8_t m_ply {};
    Repetition m_repetition;
    SearchTables m_searchTables {};
    uint8_t m_selDepth {};
    uint8_t m_rootDepth {};
    movegen::Move m_prevBestMove {};
    movegen::Move m_rootBestMove {};
    Score m_rootBestScore {};
    bool m_isPrimary { true };

    struct StackInfo {
        BitBoard board;
        movegen::Move move;
        Piece piece; /* the piece that made the move - only valid if move is not null */
        Score eval;
        movegen::Move excludedMove; /* move to skip in a singular extension search - null if none */
        uint8_t doubleExtensions; /* singular extensions of more than one ply in the line so far */
    };

    std::array<StackInfo, s_maxSearchDepth> m_stack;
    decltype(m_stack)::iterator m_stackItr = m_stack.begin();

    evaluation::StaticEvaluation m_staticEval;
};
}
