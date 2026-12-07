#include "core/bit_board.h"
#include "movegen/move_types.h"
#include "search/history_moves.h"

#include <catch2/catch_test_macros.hpp>

using namespace search;
using namespace movegen;

TEST_CASE("HistoryMoves: Updating quiet moves", "[HistoryMoves]")
{
    HistoryMoves historyMoves;

    Move quietMove = Move::create(C3, D5, false);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove) == 0);

    historyMoves.update(PlayerBlack, quietMove, 500);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove) == 500);

    /* gravity: 500 + 500 - 500 * 500 / 16384 */
    historyMoves.update(PlayerBlack, quietMove, 500);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove) == 985);

    historyMoves.update(PlayerBlack, quietMove, -985);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove) < 100);
}

TEST_CASE("HistoryMoves: Players are separated", "[HistoryMoves]")
{
    HistoryMoves historyMoves;

    Move quietMove = Move::create(E2, E4, false);

    historyMoves.update(PlayerWhite, quietMove, 300);
    REQUIRE(historyMoves.get(PlayerWhite, quietMove) == 300);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove) == 0);
}

TEST_CASE("HistoryMoves: Ignoring noisy moves", "[HistoryMoves]")
{
    HistoryMoves historyMoves;

    Move captureMove = Move::create(B2, C3, true);
    Move quietMove = Move::create(B2, B4, false);

    // only quiet moves should be updated
    historyMoves.update(PlayerBlack, captureMove, 400);
    REQUIRE(historyMoves.get(PlayerBlack, captureMove) == 0);

    historyMoves.update(PlayerBlack, quietMove, 200);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove) == 200);
}

TEST_CASE("HistoryMoves: Scores are bounded", "[HistoryMoves]")
{
    HistoryMoves historyMoves;

    Move quietMove = Move::create(G1, F3, false);

    for (int i = 0; i < 1000; i++) {
        historyMoves.update(PlayerWhite, quietMove, 100000);
    }
    REQUIRE(historyMoves.get(PlayerWhite, quietMove) <= HistoryMoves::s_maxHistory);

    for (int i = 0; i < 1000; i++) {
        historyMoves.update(PlayerWhite, quietMove, -100000);
    }
    REQUIRE(historyMoves.get(PlayerWhite, quietMove) >= -HistoryMoves::s_maxHistory);
}

TEST_CASE("HistoryMoves: Reset functionality", "[HistoryMoves]")
{
    HistoryMoves historyMoves;

    Move quietMove = Move::create(D1, H5, false);

    historyMoves.update(PlayerWhite, quietMove, 700);
    historyMoves.update(PlayerBlack, quietMove, 700);
    REQUIRE(historyMoves.get(PlayerWhite, quietMove) == 700);

    historyMoves.reset();
    REQUIRE(historyMoves.get(PlayerWhite, quietMove) == 0);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove) == 0);
}
