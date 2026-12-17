#pragma once

#include "core/thread_pool.h"
#include "core/time_manager.h"
#include "core/transposition.h"
#include "core/zobrist_hashing.h"
#include "interface/outputs.h"
#include "movegen/move_types.h"
#include "search/searcher.h"

#include "fmt/ranges.h"
#include <atomic>
#include <span>

#include <chrono>

namespace evaluation {

using search::Searcher;

class Evaluator {
public:
    Evaluator()
    {
        resizeSearchers(1);
    };

    void resizeSearchers(size_t size)
    {
        if (size == m_searchers.size()) {
            return;
        } else {
            for (size_t i = m_searchers.size(); i < size; i++) {
                m_searchers.emplace_back(Searcher::create());
            }
        }

        m_searchers.resize(size);
        m_threadPool.resize(size + 2);

        bool primarySearcher = true;
        for (auto& searcher : m_searchers) {
            searcher->setIsPrimary(std::exchange(primarySearcher, false));
        }
    }

    constexpr uint64_t getNodes() const
    {
        uint64_t totalNodes {};
        for (auto& searcher : m_searchers) {
            totalNodes += searcher->getNodes();
        }
        return totalNodes;
    }

    constexpr uint64_t getTbHits() const
    {
        uint64_t totalTbHits {};
        for (const auto& searcher : m_searchers) {
            totalTbHits += searcher->getTbHits();
        }
        return totalTbHits;
    }

    constexpr uint64_t getHistoryNodes(movegen::Move move) const
    {
        uint64_t totalNodes {};
        for (const auto& searcher : m_searchers) {
            totalNodes += searcher->getHistoryNodes(move);
        }
        return totalNodes;
    }

    constexpr movegen::Move getBestMove(const BitBoard& board, std::optional<uint8_t> depthInput = std::nullopt)
    {

        /* if a depth has been provided then make sure that we search to that depth */
        if (m_isPondering || depthInput.has_value()) {
            TimeManager::startInfinite();
        } else {
            TimeManager::start(board);
        }

        return startIterativeDeepening(depthInput.value_or(s_maxSearchDepth), board);
    }

    constexpr bool startPondering(const BitBoard& board)
    {
        if (m_isPondering || !m_ponderingEnabled)
            return false;

        m_isPondering = true;
        return getBestMoveAsync(board);
    }

    constexpr bool getBestMoveAsync(const BitBoard& board, std::optional<uint8_t> depthInput = std::nullopt)
    {
        /* the castling setup is per thread - the search thread uses the one of the caller */
        return m_threadPool.submit([this, board, depthInput, castling = core::s_castling] {
            core::s_castling = castling;
            const auto move = getBestMove(board, depthInput);

            if (m_killed.load(std::memory_order_relaxed))
                return;

            fmt::print("bestmove {}", move);
            if (m_ponderingEnabled) {
                if (m_ponderMove.has_value()) {
                    fmt::print(" ponder {}", m_ponderMove.value());
                }
            }

            fmt::println("");
            fflush(stdout);
        });
    }

    /* score of the best move of the last search (from the side to move's perspective) */
    constexpr Score getLastScore() const
    {
        return m_lastScore;
    }

    void onPonderHit(const BitBoard& board)
    {
        if (m_ponderingEnabled) {
            m_isPondering = false;

            TimeManager::start(board);
        }
    }

    void setPondering(bool enabled)
    {
        m_ponderingEnabled = enabled;
    }

    void stop()
    {
        m_isPondering = false;
        TimeManager::stop();
        Searcher::setSearchStopped(true);
    }

    void kill()
    {
        m_killed.store(true, std::memory_order_relaxed);
        stop();
    }

    constexpr void printEvaluation(const BitBoard& board, std::optional<uint8_t> depthInput = std::nullopt)
    {
        for (const auto& searcher : m_searchers) {
            searcher->printEvaluation(board, depthInput);
        }
    }

    /*
     * This method will reset search parameters
     * to be called before starting a scan
     */
    void resetTiming()
    {
        TimeManager::reset();

        for (auto& searcher : m_searchers) {
            searcher->resetNodes();
        }
    }

    /* full reset - clears all search tables, eg. for a new game */
    void reset()
    {
        TimeManager::newGame();
        resetTiming(); // full reset required
        for (auto& searcher : m_searchers) {
            searcher->reset();
        }
    }

    /* reset for a new position within the same game
     * the history tables are kept as they are still useful for the following positions */
    void resetPosition()
    {
        resetTiming();
        for (auto& searcher : m_searchers) {
            searcher->resetPosition();
        }
    }

    void updateRepetition(uint64_t hash)
    {
        for (auto& searcher : m_searchers) {
            searcher->updateRepetition(hash);
        }
    }

private:
    constexpr double pvMoveNodeFraction(movegen::Move pvMove)
    {
        const uint64_t totalNodes = getNodes();
        const uint64_t pvNodes = getHistoryNodes(pvMove);

        if (totalNodes <= 0) {
            return 1.0;
        }

        return static_cast<double>(pvNodes) / totalNodes;
    }

    /* best move changes of all searchers since the last call - averaged per searcher */
    double takeBestMoveChanges()
    {
        uint32_t changes {};
        for (auto& searcher : m_searchers) {
            changes += searcher->takeBestMoveChanges();
        }

        return static_cast<double>(changes) / m_searchers.size();
    }

    /* lazy smp: every searcher runs its own iterative deepening, sharing only the transposition table
     * the main searcher manages time and reports the search - helpers search until they're stopped */
    constexpr movegen::Move startIterativeDeepening(uint8_t depth, const BitBoard& board)
    {
        Searcher::setSearchStopped(false);

        auto& mainSearcher = m_searchers.front();
        const auto helpers = std::span(m_searchers).subspan(1);

        m_activeHelpers.store(helpers.size(), std::memory_order_relaxed);
        for (auto& helper : helpers) {
            [[maybe_unused]] const bool started = m_threadPool.submit([this, helper, depth, board, castling = core::s_castling] {
                core::s_castling = castling;
                iterativeDeepening(*helper, false, depth, board);

                if (m_activeHelpers.fetch_sub(1, std::memory_order_acq_rel) == 1) {
                    m_activeHelpers.notify_one();
                }
            });
            assert(started);
        }

        const movegen::Move bestMove = iterativeDeepening(*mainSearcher, true, depth, board);

        /* main search is done - stop the helpers and wait for them to finish */
        stop();
        for (auto active = m_activeHelpers.load(std::memory_order_acquire); active != 0; active = m_activeHelpers.load(std::memory_order_acquire)) {
            m_activeHelpers.wait(active, std::memory_order_acquire);
        }

        return bestMove;
    }

    struct AspirationWindow {
        Score alpha;
        Score beta;
        Score delta;
        uint8_t depthReduction;
        const uint8_t depth;

        explicit AspirationWindow(uint8_t depth, Score prevScore)
            : depth(depth)
        {
            if (depth >= spsa::aspirationMinDepth) {
                alpha = std::max<Score>(s_minScore, prevScore - spsa::aspirationWindow);
                beta = std::min<Score>(s_maxScore, prevScore + spsa::aspirationWindow);
            } else {
                alpha = s_minScore;
                beta = s_maxScore;
            }
            delta = spsa::aspirationWindow;
            depthReduction = 0;
        }

        inline void widenOnFailLow()
        {
            alpha = std::max<Score>(s_minScore, alpha - delta);
            beta = (alpha + beta) / 2;
            depthReduction = 0;
        }

        inline void widenOnFailHigh()
        {
            beta = std::min<Score>(s_maxScore, beta + delta);
            depthReduction++;
        }

        inline void grow()
        {
            delta *= 2;
            if (delta > spsa::aspirationMaxWindow) {
                alpha = s_minScore;
                beta = s_maxScore;
                depthReduction = 0;
            }
        }

        inline uint8_t searchDepth() const
        {
            /* noia check - don't want to overflow nor search depth 0 */
            return depthReduction < depth
                ? depth - depthReduction
                : 1;
        }
    };

    /* iterative deepening with aspiration windows for a single searcher
     * only the main searcher manages time and prints search info */
    constexpr movegen::Move iterativeDeepening(Searcher& searcher, bool isMain, uint8_t depth, const BitBoard& board)
    {
        Score bestScore = 0;
        movegen::Move bestMove;

        for (uint8_t d = 1; d <= depth; d++) {
            if (isMain && !TimeManager::timeForAnotherSearch(d, searcher.getNodes())) {
                break;
            }

            AspirationWindow window(d, bestScore);

            while (true) {
                const auto score = searcher.startSearch(window.searchDepth(), board, window.alpha, window.beta, bestMove);

                /* search was aborted (time is up or main search is done) - the result is incomplete */
                if (Searcher::isSearchStoppedGlobally() || TimeManager::hasTimedOut()) {
                    /* the unfinished search might already have found a better root move - only fully
                     * searched moves can become the best root move and the previous best move is
                     * always searched first, so a new best root move is better than the previous one */
                    if (isMain) {
                        if (const auto rootBestMove = searcher.getRootBestMove(); rootBestMove && rootBestMove.value() != bestMove) {
                            /* report the new PV, so the last reported PV matches the best move */
                            interface::printSearchInfo(m_searchers.front(), searcher.getRootBestScore(), d, getNodes(), getTbHits());
                            m_ponderMove = searcher.getPonderMove();
                            m_lastScore = searcher.getRootBestScore();
                            return rootBestMove.value();
                        }
                    }

                    return bestMove;
                }

                if (score <= window.alpha) {
                    window.widenOnFailLow();
                } else if (score >= window.beta) {
                    window.widenOnFailHigh();
                } else {
                    bestScore = score;
                    bestMove = searcher.getPvMove();

                    if (isMain) {
                        m_lastScore = score;
                        interface::printSearchInfo(m_searchers.front(), score, d, getNodes(), getTbHits());
                        m_ponderMove = searcher.getPonderMove();
                        TimeManager::updateMoveStability(bestMove, score, pvMoveNodeFraction(bestMove), takeBestMoveChanges());
                    }

                    break;
                }

                window.grow();
            }
        }

        return bestMove;
    }

    std::atomic_bool m_killed { false };

    ThreadPool m_threadPool { 3 }; /* Iterative deepening, time handler, default=1 searcher */

    std::vector<std::shared_ptr<Searcher>> m_searchers {};
    /* number of helper searchers still running */
    std::atomic<size_t> m_activeHelpers {};

    bool m_isPondering { false };
    bool m_ponderingEnabled { false };
    std::optional<movegen::Move> m_ponderMove {};

    /* score of the best move of the last search (from the side to move's perspective) */
    Score m_lastScore {};
};
}
