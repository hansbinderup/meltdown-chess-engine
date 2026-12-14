#include "core/bit_board.h"
#include "core/time_manager.h"
#include "core/transposition.h"
#include "evaluation/evaluator.h"
#include "movegen/move_types.h"
#include "parsing/fen_parser.h"
#include "spsa/parameters.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <thread>

using namespace movegen;
using namespace std::chrono_literals;

namespace {

BitBoard boardFor(Player player)
{
    const auto fen = player == PlayerWhite
        ? s_startPosFen
        : "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq - 0 1";

    const auto board = parsing::FenParser::parse(fen);
    REQUIRE(board.has_value());
    REQUIRE(board->player == player);
    return *board;
}

/* the time manager is fully static so start every test from a known state */
void resetTimeManager()
{
    /* forced move detection performs moves which prefetches from the table */
    core::TranspositionTable::setSizeMb(1);

    TimeManager::reset();
    TimeManager::setMoveOverhead(0);
}

/* node fraction that makes the node scale factor 1.0 - keeps the other factors isolated */
double neutralNodeFraction()
{
    return spsa::timeManNodeFracBase / 100.0 - 100.0 / spsa::timeManNodeFracMultiplier;
}

}

TEST_CASE("TimeManager: Always search the first depth", "[TimeManager]")
{
    resetTimeManager();
    TimeManager::start(boardFor(PlayerWhite));
    TimeManager::stop();

    REQUIRE(TimeManager::hasTimedOut());
    REQUIRE(TimeManager::timeForAnotherSearch(0));
    REQUIRE(TimeManager::timeForAnotherSearch(1));
    REQUIRE_FALSE(TimeManager::timeForAnotherSearch(2));
}

TEST_CASE("TimeManager: Stop and restart", "[TimeManager]")
{
    resetTimeManager();
    TimeManager::startInfinite();
    REQUIRE_FALSE(TimeManager::hasTimedOut());

    TimeManager::stop();
    REQUIRE(TimeManager::hasTimedOut());

    /* starting a new search must clear the timeout */
    TimeManager::startInfinite();
    REQUIRE_FALSE(TimeManager::hasTimedOut());

    TimeManager::stop();
    TimeManager::start(boardFor(PlayerWhite));
    REQUIRE_FALSE(TimeManager::hasTimedOut());
}

TEST_CASE("TimeManager: Infinite search never times out", "[TimeManager]")
{
    SECTION("Explicit infinite")
    {
        resetTimeManager();
        TimeManager::startInfinite();
    }

    SECTION("No time and no increment given")
    {
        resetTimeManager();
        TimeManager::start(boardFor(PlayerWhite));
    }

    TimeManager::updateTimeout();
    REQUIRE_FALSE(TimeManager::hasTimedOut());
    REQUIRE(TimeManager::timeForAnotherSearch(2));
    REQUIRE(TimeManager::timeForAnotherSearch(64));
}

TEST_CASE("TimeManager: Fixed move time", "[TimeManager]")
{
    SECTION("Zero move time times out immediately")
    {
        resetTimeManager();
        TimeManager::setMoveTime(0);
        TimeManager::start(boardFor(PlayerWhite));

        TimeManager::updateTimeout();
        REQUIRE(TimeManager::hasTimedOut());
        REQUIRE_FALSE(TimeManager::timeForAnotherSearch(2));
    }

    SECTION("Move time overrides the clock")
    {
        resetTimeManager();
        TimeManager::setWhiteTime(1);
        TimeManager::setMoveTime(100'000);
        TimeManager::start(boardFor(PlayerWhite));

        TimeManager::updateTimeout();
        REQUIRE_FALSE(TimeManager::hasTimedOut());
        REQUIRE(TimeManager::timeForAnotherSearch(2));
    }

    SECTION("Increment is not part of the move time")
    {
        resetTimeManager();
        TimeManager::setMoveTime(0);
        TimeManager::setWhiteMoveInc(100'000);
        TimeManager::start(boardFor(PlayerWhite));

        TimeManager::updateTimeout();
        REQUIRE(TimeManager::hasTimedOut());
    }

    SECTION("Move overhead is subtracted from the move time")
    {
        resetTimeManager();
        TimeManager::setMoveOverhead(100'000);
        TimeManager::setMoveTime(100'000);
        TimeManager::start(boardFor(PlayerWhite));

        TimeManager::updateTimeout();
        REQUIRE(TimeManager::hasTimedOut());
    }

    SECTION("Hard limit is reached")
    {
        resetTimeManager();
        TimeManager::setMoveTime(20);
        TimeManager::start(boardFor(PlayerWhite));

        TimeManager::updateTimeout();
        REQUIRE_FALSE(TimeManager::hasTimedOut());

        std::this_thread::sleep_for(50ms);

        TimeManager::updateTimeout();
        REQUIRE(TimeManager::hasTimedOut());
        REQUIRE_FALSE(TimeManager::timeForAnotherSearch(2));
    }
}

TEST_CASE("TimeManager: Clock of the side to move is used", "[TimeManager]")
{
    resetTimeManager();
    TimeManager::setMoveOverhead(50);

    /* white is (almost) flagging - black has plenty of time */
    TimeManager::setWhiteTime(1);
    TimeManager::setBlackTime(100'000);

    TimeManager::start(boardFor(PlayerWhite));
    TimeManager::updateTimeout();
    REQUIRE(TimeManager::hasTimedOut());

    TimeManager::start(boardFor(PlayerBlack));
    TimeManager::updateTimeout();
    REQUIRE_FALSE(TimeManager::hasTimedOut());
    REQUIRE(TimeManager::timeForAnotherSearch(2));
}

TEST_CASE("TimeManager: Increment of the side to move is used", "[TimeManager]")
{
    resetTimeManager();
    TimeManager::setWhiteTime(1'000);
    TimeManager::setBlackTime(1'000);
    TimeManager::setBlackMoveInc(10'000);

    /* without increment the hard limit is a fraction of the clock - with a large increment
     * it is capped by the remaining time */
    TimeManager::start(boardFor(PlayerWhite));
    std::this_thread::sleep_for(300ms);
    TimeManager::updateTimeout();
    REQUIRE(TimeManager::hasTimedOut());

    TimeManager::start(boardFor(PlayerBlack));
    std::this_thread::sleep_for(300ms);
    TimeManager::updateTimeout();
    REQUIRE_FALSE(TimeManager::hasTimedOut());
}

TEST_CASE("TimeManager: Move overhead larger than the remaining time", "[TimeManager]")
{
    resetTimeManager();
    TimeManager::setMoveOverhead(1'000);
    TimeManager::setWhiteTime(10);

    /* no time left after the overhead - stop as soon as the first depth is done */
    TimeManager::start(boardFor(PlayerWhite));
    TimeManager::updateTimeout();
    REQUIRE(TimeManager::hasTimedOut());
    REQUIRE_FALSE(TimeManager::timeForAnotherSearch(2));
}

TEST_CASE("TimeManager: Hard limit never exceeds the remaining time", "[TimeManager]")
{
    resetTimeManager();

    /* a single move left would give us the full clock without the limit */
    TimeManager::setWhiteTime(100);
    TimeManager::setMovesToGo(1);
    TimeManager::start(boardFor(PlayerWhite));

    TimeManager::updateTimeout();
    REQUIRE_FALSE(TimeManager::hasTimedOut());

    std::this_thread::sleep_for(100ms);

    TimeManager::updateTimeout();
    REQUIRE(TimeManager::hasTimedOut());
}

TEST_CASE("TimeManager: Regular time control leaves time for later moves", "[TimeManager]")
{
    resetTimeManager();
    TimeManager::setWhiteTime(60'000);
    TimeManager::setWhiteMoveInc(1'000);
    TimeManager::start(boardFor(PlayerWhite));

    TimeManager::updateTimeout();
    REQUIRE_FALSE(TimeManager::hasTimedOut());
    REQUIRE(TimeManager::timeForAnotherSearch(2));
}

TEST_CASE("TimeManager: Forced moves only search a single depth", "[TimeManager]")
{
    /* white king is in check and can only capture the rook on b2 */
    const auto board = parsing::FenParser::parse("k7/8/8/8/8/8/1r6/K1r5 w - - 0 1");
    REQUIRE(board.has_value());

    resetTimeManager();
    TimeManager::setWhiteTime(60'000);
    TimeManager::setWhiteMoveInc(1'000);
    TimeManager::start(*board);

    REQUIRE(TimeManager::timeForAnotherSearch(1));
    REQUIRE_FALSE(TimeManager::timeForAnotherSearch(2));

    /* only the soft limit is affected */
    TimeManager::updateTimeout();
    REQUIRE_FALSE(TimeManager::hasTimedOut());
}

TEST_CASE("TimeManager: Node fraction scales the soft limit", "[TimeManager]")
{
    const Move move = Move::create(E2, E4, false);

    resetTimeManager();
    TimeManager::setMoveTime(100'000);
    TimeManager::start(boardFor(PlayerWhite));

    /* all nodes spent on the best move scales the soft limit down to nothing */
    TimeManager::updateMoveStability(move, 0, spsa::timeManNodeFracBase / 100.0);
    REQUIRE_FALSE(TimeManager::timeForAnotherSearch(2));

    /* a less dominant best move gives the time back */
    TimeManager::updateMoveStability(move, 0, neutralNodeFraction());
    REQUIRE(TimeManager::timeForAnotherSearch(2));

    /* the soft limit only decides if we start another depth - it never stops the search */
    TimeManager::updateMoveStability(move, 0, spsa::timeManNodeFracBase / 100.0);
    TimeManager::updateTimeout();
    REQUIRE_FALSE(TimeManager::hasTimedOut());
}

TEST_CASE("TimeManager: Stable best move reduces the soft limit", "[TimeManager]")
{
    const Move move = Move::create(E2, E4, false);
    const Move otherMove = Move::create(D2, D4, false);

    /* soft limit is 200ms - first iteration scales it by 2.5 */
    resetTimeManager();
    TimeManager::setMoveTime(200);
    TimeManager::start(boardFor(PlayerWhite));
    TimeManager::updateMoveStability(move, 0, neutralNodeFraction());

    std::this_thread::sleep_for(300ms);

    /* 300ms < 2.5 * 200ms */
    REQUIRE(TimeManager::timeForAnotherSearch(2));

    /* a new best move keeps the scale */
    TimeManager::updateMoveStability(otherMove, 0, neutralNodeFraction());
    REQUIRE(TimeManager::timeForAnotherSearch(2));

    /* 300ms > 1.2 * 200ms */
    TimeManager::updateMoveStability(otherMove, 0, neutralNodeFraction());
    REQUIRE_FALSE(TimeManager::timeForAnotherSearch(2));

    for (int i = 0; i < 10; i++) {
        TimeManager::updateMoveStability(otherMove, 0, neutralNodeFraction());
    }
    REQUIRE_FALSE(TimeManager::timeForAnotherSearch(2));
}

TEST_CASE("TimeManager: Score trend is only used from depth 7", "[TimeManager]")
{
    const auto moves = std::to_array<Move>({
        Move::create(E2, E4, false),
        Move::create(D2, D4, false),
        Move::create(C2, C4, false),
        Move::create(G1, F3, false),
    });

    const auto fullTrend = static_cast<Score>(spsa::timeManScoreTrendDivisor);

    /* soft limit is 200ms - a new best move every iteration scales it by 2.5 */
    resetTimeManager();
    TimeManager::setMoveTime(200);
    TimeManager::start(boardFor(PlayerWhite));

    /* falling score - gets the maximum extra time */
    TimeManager::updateMoveStability(moves[0], 0, neutralNodeFraction());
    TimeManager::updateMoveStability(moves[1], -fullTrend, neutralNodeFraction());

    std::this_thread::sleep_for(600ms);

    /* 600ms < 2.5 * 1.5 * 200ms */
    REQUIRE(TimeManager::timeForAnotherSearch(7));

    /* 600ms > 2.5 * 200ms */
    REQUIRE_FALSE(TimeManager::timeForAnotherSearch(6));

    /* unchanged score - 600ms > 2.5 * 1.0 * 200ms */
    TimeManager::updateMoveStability(moves[2], -fullTrend, neutralNodeFraction());
    REQUIRE_FALSE(TimeManager::timeForAnotherSearch(7));

    /* rising score - 600ms > 2.5 * 0.85 * 200ms */
    TimeManager::updateMoveStability(moves[3], fullTrend, neutralNodeFraction());
    REQUIRE_FALSE(TimeManager::timeForAnotherSearch(7));
}

TEST_CASE("TimeManager: Soft node limit", "[TimeManager]")
{
    resetTimeManager();
    TimeManager::setNodeLimits(1000, 5000);
    TimeManager::startInfinite();

    /* the first depth is always searched */
    REQUIRE(TimeManager::timeForAnotherSearch(1, 2000));

    REQUIRE(TimeManager::timeForAnotherSearch(2, 999));
    REQUIRE_FALSE(TimeManager::timeForAnotherSearch(2, 1000));
    REQUIRE(TimeManager::hardNodeLimit() == 5000);

    /* limits are cleared by a reset */
    TimeManager::reset();
    REQUIRE(TimeManager::timeForAnotherSearch(2, 1000000));
}

TEST_CASE("TimeManager: Hard node limit stops the search", "[TimeManager]")
{
    resetTimeManager();
    core::TranspositionTable::setSizeMb(16);

    evaluation::Evaluator evaluator;
    evaluator.reset();

    const auto board = parsing::FenParser::parse("r3k2r/2pb1ppp/2pp1q2/p7/1nP1B3/1P2P3/P2N1PPP/R2QK2R w KQkq a6 0 14");
    REQUIRE(board.has_value());

    constexpr uint64_t hardLimit = 5000;
    TimeManager::setNodeLimits(hardLimit, hardLimit);

    const auto move = evaluator.getBestMove(*board);

    REQUIRE_FALSE(move.isNull());
    /* the limit is checked after every searched move of the main searcher, so a node can still finish
     * the sub searches it started before its next move (eg. null move or singular search) - a few
     * nodes over the limit is expected, a full iteration over it is not */
    REQUIRE(evaluator.getNodes() >= hardLimit);
    REQUIRE(evaluator.getNodes() <= hardLimit + 64);
}
