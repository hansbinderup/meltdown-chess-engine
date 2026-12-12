#pragma once

#include "core/bit_board.h"
#include "core/board_defs.h"
#include "core/move_handling.h"
#include "movegen/move_types.h"
#include "spsa/parameters.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>
#include <optional>

class TimeManager {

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

        double scalingFactor = s_pvMoveStabilityFactor;
        scalingFactor *= s_pvNodeScaleFactor;

        /* score is usually unstable in early depths - only follow the score trend when we expect
         * the score to be "stable" */
        if (depth >= 7) {
            scalingFactor *= s_pvScoreTrendFactor;
        }

        const auto adjustedTimeLimit = s_softTimeLimit * scalingFactor;
        return timeSpent < adjustedTimeLimit;
    }

    static inline void start(const BitBoard& board)
    {
        s_startTime = std::chrono::steady_clock::now();
        setupTimeControls(board);
        s_timedOut = false;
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
        s_previousPvScore.reset();
        s_pvMoveStability = 0;
        s_pvMoveStabilityFactor = 1.0;
        s_pvScoreTrendFactor = 1.0;
        s_pvNodeScaleFactor = 1.0;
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

    /* updates move/node stability counters, the score trend and scaling factors
     *
     * - if pvMove remains the same across iterations, increment move stability
     *   -> higher move stability reduces the soft time limit
     *
     * - if pvScore drops compared to the previous score, increase the soft time limit
     *   -> a falling score is where extra time is needed the most, a rising score is the
     *      safest place to save time
     *
     * - if pvNodes increases, compute a scaling factor based on the relative growth
     *   -> larger node growth = lower scale factor = more aggressive cutoff
     *
     * - a standardized stability table (from Stash) is used to compute the move scale multiplier
     *
     * - stores pvMove, pvScore, and pvNodes for use in the next iteration */
    static inline void updateMoveStability(movegen::Move pvMove, Score pvScore, double nodeFraction)
    {
        if (s_previousPvMove.has_value() && pvMove == *s_previousPvMove) {
            s_pvMoveStability++;
        } else {
            s_pvMoveStability = 0;
        }

        if (s_previousPvScore.has_value()) {
            /* positive when the score is falling */
            const double scoreDrop = static_cast<int32_t>(*s_previousPvScore) - pvScore;
            s_pvScoreTrendFactor = std::clamp(1.0 + scoreDrop / spsa::timeManScoreTrendDivisor, s_minScoreTrendFactor, s_maxScoreTrendFactor);
        }

        const double nodeBaseFrac = spsa::timeManNodeFracBase / 100.0 - nodeFraction;
        s_pvNodeScaleFactor = nodeBaseFrac * spsa::timeManNodeFracMultiplier / 100.0;

        /* pretty much standardized table used by several engines (originally from Stash) */
        constexpr auto pvMoveStabilityTable = std::to_array<double>({ 2.5, 1.2, 0.9, 0.8, 0.75 });

        /* update scaling factor */
        s_pvMoveStabilityFactor = pvMoveStabilityTable[std::min<uint8_t>(s_pvMoveStability, 4)];

        /* update for next check */
        s_previousPvMove = pvMove;
        s_previousPvScore = pvScore;
    }

private:
    static inline void setupTimeControls(const BitBoard& board)
    {
        using namespace std::chrono;

        const auto timeInput = board.player == PlayerWhite ? s_whiteTime : s_blackTime;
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
            const auto baseTime = (s_movesToGo
                                          ? timeLeft / s_movesToGo
                                          : timeLeft * spsa::timeManBaseFrac / 1000.0)
                + timeInc * spsa::timeManIncFrac / 100.0;

            const auto limitTime = duration_cast<milliseconds>(timeLeft * spsa::timeManLimitFrac / 100.0);

            s_softTimeLimit = std::min(limitTime, duration_cast<milliseconds>(spsa::timeManSoftFrac / 100.0 * baseTime));
            s_hardTimeLimit = std::min(limitTime, duration_cast<milliseconds>(spsa::timeManHardFrac / 100.0 * baseTime));

            /* the move is forced - search a single depth (to have a PV move) and save the time for later */
            if (core::countLegalMoves(board, 2) == 1) {
                s_softTimeLimit = Duration::zero();
            }
        }
    }

    /* time manager operates in milliseconds so scale the duration for easier conversion */
    using Duration = std::chrono::duration<double, std::milli>;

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
    static inline std::optional<Score> s_previousPvScore;

    /* counters to check for how long the given parameter has been stable - higher is better */
    static inline uint8_t s_pvMoveStability { 0 };

    /* multiplier for soft limit - adjusted based on stability */
    static inline double s_pvMoveStabilityFactor { 1.0 };
    static inline double s_pvScoreTrendFactor { 1.0 };

    /* limits of the score trend factor */
    constexpr static inline double s_minScoreTrendFactor { 0.85 };
    constexpr static inline double s_maxScoreTrendFactor { 1.5 };
    static inline double s_pvNodeScaleFactor { 1.0 };

    /* allow some extra time for processing etc */
    static inline Duration s_moveOverhead { s_defaultMoveOverhead };
};
