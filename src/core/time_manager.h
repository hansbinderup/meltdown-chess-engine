#pragma once

#include "core/bit_board.h"
#include "core/board_defs.h"
#include "core/move_handling.h"
#include "movegen/move_types.h"
#include "spsa/parameters.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

class TimeManager {
    /* time manager operates in milliseconds so scale the duration for easier conversion */
    using Duration = std::chrono::duration<double, std::milli>;

public:
    static inline bool timeForAnotherSearch(uint8_t depth, uint64_t nodes = 0)
    {
        /* always search at least one depth to ensure we have a PV move */
        if (depth <= 1) {
            return true;
        }

        if (hasTimedOut() || nodes >= s_softNodeLimit) {
            return false;
        }

        const Duration timeSpent = std::chrono::steady_clock::now() - s_startTime;
        return timeSpent < scaledSoftTimeLimit(depth);
    }

    /* soft limit scaled by how stable the search is - no new depth is started once it's reached */
    static inline Duration scaledSoftTimeLimit(uint8_t depth)
    {
        double scalingFactor = s_pvMoveStabilityFactor;
        scalingFactor *= s_bestMoveInstabilityFactor;
        scalingFactor *= s_pvNodeScaleFactor;

        /* score is usually unstable in early depths - only follow the score trend when we expect
         * the score to be "stable" */
        if (depth >= 7) {
            scalingFactor *= s_pvScoreTrendFactor;
        }

        return s_softTimeLimit * scalingFactor;
    }

    static inline void start(const BitBoard& board)
    {
        s_startTime = std::chrono::steady_clock::now();
        setupTimeControls(board);
        s_timedOut = false;
    }

    /* forget everything carried over from the previous moves, eg. for a new game */
    static inline void newGame()
    {
        s_lastSearchScore.reset();
    }

    static inline void startInfinite()
    {
        s_startTime = std::chrono::steady_clock::now();
        s_softTimeLimit = Duration::max();
        s_hardTimeLimit = Duration::max();
        s_timedOut = false;
    }

    static inline void updateTimeout()
    {
        const Duration timeSpent = std::chrono::steady_clock::now() - s_startTime;
        if (timeSpent >= s_hardTimeLimit) {
            s_timedOut.store(true, std::memory_order_relaxed);
        }
    }

    static inline bool hasTimedOut()
    {
        /* called from engine loop - so ensure lock free */
        return s_timedOut.load(std::memory_order_relaxed);
    }

    static inline void stop()
    {
        s_timedOut = true;
    }

    static inline auto timeElapsedMs()
    {
        const auto now = std::chrono::steady_clock::now();
        return duration_cast<std::chrono::milliseconds>(now - s_startTime);
    }

    /* soft limit: no new iteration is started once reached
     * hard limit: the search is stopped once reached (counted by the main searcher) */
    static inline void setNodeLimits(uint64_t softLimit, uint64_t hardLimit)
    {
        s_softNodeLimit = softLimit;
        s_hardNodeLimit = hardLimit;
    }

    static inline uint64_t hardNodeLimit()
    {
        return s_hardNodeLimit;
    }

    static inline void reset()
    {
        s_whiteTime = Duration::zero();
        s_blackTime = Duration::zero();
        s_whiteMoveInc = Duration::zero();
        s_blackMoveInc = Duration::zero();
        s_movesToGo = 0;
        s_moveTime.reset();
        s_timedOut = false;
        s_softNodeLimit = s_noNodeLimit;
        s_hardNodeLimit = s_noNodeLimit;

        s_previousPvMove.reset();
        s_pvMoveStability = 0;
        s_pvMoveStabilityFactor = 1.0;
        s_bestMoveChanges = 0.0;
        s_bestMoveInstabilityFactor = 1.0;
        s_pvScoreTrendFactor = 1.0;
        s_pvNodeScaleFactor = 1.0;

        /* the score of the previous search is kept - it's the reference for the score trend of this search
         * (the previous search was our previous move or the ponder search, so it's from our perspective) */
        s_previousMoveScore = s_lastSearchScore;
        s_iterationScoresValid = false;
        s_iterationScoreIndex = 0;
    }

    static inline void setWhiteTime(uint64_t time)
    {
        s_whiteTime = std::chrono::milliseconds(time);
    }

    static inline void setBlackTime(uint64_t time)
    {
        s_blackTime = std::chrono::milliseconds(time);
    }

    static inline void setMovesToGo(uint64_t moves)
    {
        s_movesToGo = moves;
    }

    static inline void setMoveTime(uint64_t time)
    {
        s_moveTime = std::chrono::milliseconds(time);
    }

    static inline void setWhiteMoveInc(uint64_t inc)
    {
        s_whiteMoveInc = std::chrono::milliseconds(inc);
    }

    static inline void setBlackMoveInc(uint64_t inc)
    {
        s_blackMoveInc = std::chrono::milliseconds(inc);
    }

    static inline void setMoveOverhead(uint64_t moveOverhead)
    {
        s_moveOverhead = std::chrono::milliseconds(moveOverhead);
    }

    /* updates the stability factors after every finished depth
     *
     * - pvMove: the number of depths the best move has stayed the same
     *   -> a stable best move reduces the soft limit
     *
     * - bestMoveChanges: how often the best root move changed during the last depth (averaged over all threads)
     *   -> the changes are aged out by halving them every depth, so recent changes weigh the most
     *   -> unlike the depth counter, a single late change doesn't throw away all the stability
     *
     * - pvScore: compared with the score of the previous move and the score from a few depths ago
     *   -> a falling score is where extra time is needed the most, a rising score is the safest place to save time
     *   -> comparing with older scores smooths out the noise of a single depth
     *
     * - nodeFraction: the share of nodes spent on the best move
     *   -> larger share = lower scale factor = more aggressive cutoff */
    static inline void updateMoveStability(movegen::Move pvMove, Score pvScore, double nodeFraction, double bestMoveChanges)
    {
        if (s_previousPvMove.has_value() && pvMove == *s_previousPvMove) {
            s_pvMoveStability = std::min<uint8_t>(s_pvMoveStability + 1, s_pvMoveStabilityTable.size() - 1);
        } else {
            s_pvMoveStability = 0;
        }
        s_pvMoveStabilityFactor = s_pvMoveStabilityTable[s_pvMoveStability];

        s_bestMoveChanges = s_bestMoveChanges / 2.0 + bestMoveChanges;
        s_bestMoveInstabilityFactor = 1.0 + s_bestMoveChanges * spsa::timeManInstabilityMul / 100.0;

        updateScoreTrend(pvScore);

        const double nodeBaseFrac = spsa::timeManNodeFracBase / 100.0 - nodeFraction;
        s_pvNodeScaleFactor = nodeBaseFrac * spsa::timeManNodeFracMultiplier / 100.0;

        /* update for next check */
        s_previousPvMove = pvMove;
        s_lastSearchScore = pvScore;
    }

private:
    /* score trend: positive when the score is falling compared to the previous move and to the score
     * of a few depths ago (the oldest entry of the iteration scores) */
    static inline void updateScoreTrend(Score pvScore)
    {
        if (!s_iterationScoresValid) {
            /* the first depth of a search - without a previous move there's no trend yet */
            s_iterationScores.fill(s_previousMoveScore.value_or(pvScore));
            s_iterationScoresValid = true;
        }

        const double moveDrop = s_previousMoveScore.has_value() ? static_cast<int32_t>(*s_previousMoveScore) - pvScore : 0;
        const double iterationDrop = static_cast<int32_t>(s_iterationScores[s_iterationScoreIndex]) - pvScore;

        const double trend = (moveDrop * spsa::timeManTrendPrevWeight + iterationDrop * spsa::timeManTrendIterWeight) / 10000.0;
        s_pvScoreTrendFactor = std::clamp(1.0 + trend, s_minScoreTrendFactor, s_maxScoreTrendFactor);

        s_iterationScores[s_iterationScoreIndex] = pvScore;
        s_iterationScoreIndex = (s_iterationScoreIndex + 1) % s_iterationScores.size();
    }

    /* scales the base time by how far the game is
     * - few moves played: many moves are still to come, so save time for later
     * - later in the game: the moves still to come are fewer and simpler, so spend more of the clock now
     * the factor is 1.0 around move 20 (ply 40) */
    static inline double gamePlyFactor(const BitBoard& board)
    {
        const uint32_t fullMoves = std::max<uint32_t>(board.fullMoves, 1);
        const uint32_t ply = (fullMoves - 1) * 2 + (board.player == PlayerBlack ? 1 : 0);

        const double factor = (spsa::timeManPlyBase + spsa::timeManPlyMul / 10.0 * std::sqrt(ply + 3.0)) / 100.0;
        return std::clamp(factor, s_minPlyFactor, s_maxPlyFactor);
    }

    /* more time on the clock allows a slightly larger share of it per move - 1.0 at 10 seconds */
    static inline double timeLeftFactor(Duration timeLeft)
    {
        const double seconds = std::max(timeLeft.count(), 1.0) / 1000.0;
        const double factor = 1.0 + spsa::timeManLogTimeMul / 100.0 * std::log10(seconds / 10.0);
        return std::clamp(factor, s_minTimeLeftFactor, s_maxTimeLeftFactor);
    }

    /* use less time when we're behind on the clock - scaled by the relative time deficit */
    static inline double clockDeficitFactor(Duration ourTime, Duration theirTime)
    {
        /* the opponent's clock wasn't given */
        if (theirTime.count() <= 0) {
            return 1.0;
        }

        const double advantage = (ourTime - theirTime).count() / (1.0 + ourTime.count() + theirTime.count());
        return 1.0 + spsa::timeManBehindMul / 100.0 * std::min(advantage, 0.0);
    }

    static inline void setupTimeControls(const BitBoard& board)
    {
        using namespace std::chrono;

        const auto timeInput = board.player == PlayerWhite ? s_whiteTime : s_blackTime;
        const auto opponentTime = board.player == PlayerWhite ? s_blackTime : s_whiteTime;
        const auto timeInc = board.player == PlayerWhite ? s_whiteMoveInc : s_blackMoveInc;
        const auto timeLeft = subtractOverhead(timeInput);

        if (s_moveTime) {
            /* fixed time per move - the increment is not part of it */
            s_softTimeLimit = subtractOverhead(s_moveTime.value());
            s_hardTimeLimit = s_softTimeLimit;
        } else if (timeInput.count() == 0 && timeInc.count() == 0) {
            /* no time was specified - search until stopped */
            s_softTimeLimit = Duration::max();
            s_hardTimeLimit = s_softTimeLimit;
        } else {
            /* The above are "fixed" time controls. In real life we have to manage time ourselves.
             * Our time management model is based on the write from Sam Roelants:
             * https://github.com/sroelants/simbelmyne/blob/main/docs/time-management.md */

            /* if no "movesToGo" is provided then try to estimate one using our base parameters */
            auto baseTime = (s_movesToGo
                                    ? timeLeft / s_movesToGo
                                    : timeLeft * spsa::timeManBaseFrac / 1000.0)
                + timeInc * spsa::timeManIncFrac / 100.0;

            /* with movesToGo the remaining moves are known - otherwise spend more as the game goes on */
            if (!s_movesToGo) {
                baseTime *= gamePlyFactor(board) * timeLeftFactor(timeLeft);
            }

            /* with a single move to go the opponent might already have the time of the next period */
            if (s_movesToGo != 1) {
                baseTime *= clockDeficitFactor(timeInput, opponentTime);
            }

            const auto limitTime = duration_cast<milliseconds>(timeLeft * spsa::timeManLimitFrac / 100.0);

            s_softTimeLimit = std::min(limitTime, duration_cast<milliseconds>(spsa::timeManSoftFrac / 100.0 * baseTime));
            s_hardTimeLimit = std::min(limitTime, duration_cast<milliseconds>(spsa::timeManHardFrac / 100.0 * baseTime));

            /* the move is forced - search a single depth (to have a PV move) and save the time for later */
            if (core::countLegalMoves(board, 2) == 1) {
                s_softTimeLimit = Duration::zero();
            }
        }
    }

    /* ensure that we don't overflow when subtracting overhead */
    constexpr static inline Duration subtractOverhead(const Duration& duration)
    {
        if (s_moveOverhead > duration) {
            return Duration::zero();
        } else {
            return duration - s_moveOverhead;
        }
    }

    static inline Duration s_whiteTime {};
    static inline Duration s_blackTime {};
    static inline uint64_t s_movesToGo {};
    static inline std::optional<Duration> s_moveTime {};
    static inline Duration s_whiteMoveInc {};
    static inline Duration s_blackMoveInc {};

    static inline TimePoint s_startTime;
    static inline Duration s_softTimeLimit;
    static inline Duration s_hardTimeLimit;

    static inline std::atomic_bool s_timedOut;

    static constexpr uint64_t s_noNodeLimit { std::numeric_limits<uint64_t>::max() };
    static inline uint64_t s_softNodeLimit { s_noNodeLimit };
    static inline uint64_t s_hardNodeLimit { s_noNodeLimit };

    /* stability storage - so we can compare with previous iteration */
    static inline std::optional<movegen::Move> s_previousPvMove;

    /* number of depths the best move has been stable - higher is better */
    static inline uint8_t s_pvMoveStability { 0 };

    /* scale per number of stable depths - milder than the classic table (2.5, 1.2, 0.9, 0.8, 0.75)
     * as a best move change is also covered by the best move changes */
    constexpr static inline auto s_pvMoveStabilityTable = std::to_array<double>({ 1.4, 1.15, 1.0, 0.9, 0.82, 0.77, 0.75 });

    /* best move changes of all threads, halved every depth */
    static inline double s_bestMoveChanges { 0.0 };

    /* score of the latest finished depth - kept across searches, cleared for a new game */
    static inline std::optional<Score> s_lastSearchScore;

    /* score of the previous move (the previous search) - reference for the score trend */
    static inline std::optional<Score> s_previousMoveScore;

    /* scores of the latest depths - the oldest one is compared with the newest score */
    static inline std::array<Score, 4> s_iterationScores {};
    static inline size_t s_iterationScoreIndex { 0 };
    static inline bool s_iterationScoresValid { false };

    /* multipliers for soft limit - adjusted based on stability */
    static inline double s_pvMoveStabilityFactor { 1.0 };
    static inline double s_bestMoveInstabilityFactor { 1.0 };
    static inline double s_pvScoreTrendFactor { 1.0 };
    static inline double s_pvNodeScaleFactor { 1.0 };

    /* limits of the score trend factor */
    constexpr static inline double s_minScoreTrendFactor { 0.8 };
    constexpr static inline double s_maxScoreTrendFactor { 1.6 };

    /* limits of the base time factors */
    constexpr static inline double s_minPlyFactor { 0.5 };
    constexpr static inline double s_maxPlyFactor { 1.5 };
    constexpr static inline double s_minTimeLeftFactor { 0.7 };
    constexpr static inline double s_maxTimeLeftFactor { 1.3 };

    /* allow some extra time for processing etc */
    static inline Duration s_moveOverhead { s_defaultMoveOverhead };
};
