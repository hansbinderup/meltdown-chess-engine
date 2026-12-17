#include "core/bit_board.h"
#include "movegen/move_types.h"
#include "search/history_moves.h"

#include <catch2/catch_test_macros.hpp>

using namespace search;
using namespace movegen;

constexpr uint64_t s_noThreats { 0 };

TEST_CASE("HistoryMoves: Updating quiet moves", "[HistoryMoves]")
{
    HistoryMoves historyMoves;

    Move quietMove = Move::create(C3, D5, false);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove, s_noThreats) == 0);

    historyMoves.update(PlayerBlack, quietMove, s_noThreats, 500);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove, s_noThreats) == 500);

    /* gravity: 500 + 500 - 500 * 500 / 16384 */
    historyMoves.update(PlayerBlack, quietMove, s_noThreats, 500);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove, s_noThreats) == 985);

    historyMoves.update(PlayerBlack, quietMove, s_noThreats, -985);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove, s_noThreats) < 100);
}

TEST_CASE("HistoryMoves: Players are separated", "[HistoryMoves]")
{
    HistoryMoves historyMoves;

    Move quietMove = Move::create(E2, E4, false);

    historyMoves.update(PlayerWhite, quietMove, s_noThreats, 300);
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, s_noThreats) == 300);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove, s_noThreats) == 0);
}

TEST_CASE("HistoryMoves: Threatened squares are separated", "[HistoryMoves]")
{
    HistoryMoves historyMoves;

    Move quietMove = Move::create(F3, E5, false);
    const uint64_t fromThreatened = 1ULL << F3;
    const uint64_t toThreatened = 1ULL << E5;

    historyMoves.update(PlayerWhite, quietMove, fromThreatened, 400);
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, fromThreatened) == 400);
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, s_noThreats) == 0);
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, toThreatened) == 0);
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, fromThreatened | toThreatened) == 0);

    /* threats on other squares don't matter */
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, fromThreatened | (1ULL << A1)) == 400);

    historyMoves.update(PlayerWhite, quietMove, toThreatened, -200);
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, toThreatened) == -200);
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, fromThreatened) == 400);

    historyMoves.reset();
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, fromThreatened) == 0);
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, toThreatened) == 0);
}

TEST_CASE("HistoryMoves: Ignoring noisy moves", "[HistoryMoves]")
{
    HistoryMoves historyMoves;

    Move captureMove = Move::create(B2, C3, true);
    Move quietMove = Move::create(B2, B4, false);

    // only quiet moves should be updated
    historyMoves.update(PlayerBlack, captureMove, s_noThreats, 400);
    REQUIRE(historyMoves.get(PlayerBlack, captureMove, s_noThreats) == 0);

    historyMoves.update(PlayerBlack, quietMove, s_noThreats, 200);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove, s_noThreats) == 200);
}

TEST_CASE("HistoryMoves: Scores are bounded", "[HistoryMoves]")
{
    HistoryMoves historyMoves;

    Move quietMove = Move::create(G1, F3, false);

    for (int i = 0; i < 1000; i++) {
        historyMoves.update(PlayerWhite, quietMove, s_noThreats, 100000);
    }
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, s_noThreats) <= s_maxHistory);

    for (int i = 0; i < 1000; i++) {
        historyMoves.update(PlayerWhite, quietMove, s_noThreats, -100000);
    }
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, s_noThreats) >= -s_maxHistory);
}

TEST_CASE("HistoryMoves: Reset functionality", "[HistoryMoves]")
{
    HistoryMoves historyMoves;

    Move quietMove = Move::create(D1, H5, false);

    historyMoves.update(PlayerWhite, quietMove, s_noThreats, 700);
    historyMoves.update(PlayerBlack, quietMove, s_noThreats, 700);
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, s_noThreats) == 700);

    historyMoves.reset();
    REQUIRE(historyMoves.get(PlayerWhite, quietMove, s_noThreats) == 0);
    REQUIRE(historyMoves.get(PlayerBlack, quietMove, s_noThreats) == 0);
}
