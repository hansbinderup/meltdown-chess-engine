#include "movegen/move_types.h"
#include "parsing/fen_parser.h"
#include "search/capture_history.h"

#include <catch2/catch_test_macros.hpp>

using namespace search;
using namespace movegen;

TEST_CASE("CaptureHistory: Updating captures", "[CaptureHistory]")
{
    CaptureHistory captureHistory;

    /* white knight on c3 can capture pawn on d5 or knight on b5 */
    const auto board = parsing::FenParser::parse("4k3/8/8/1n1p4/8/2N5/8/4K3 w - - 0 1").value();

    const Move takePawn = Move::create(C3, D5, true);
    const Move takeKnight = Move::create(C3, B5, true);

    REQUIRE(captureHistory.get(board, takePawn) == 0);

    captureHistory.update(board, takePawn, 400);
    REQUIRE(captureHistory.get(board, takePawn) == 400);

    /* different captured piece - separate entry */
    REQUIRE(captureHistory.get(board, takeKnight) == 0);

    captureHistory.update(board, takeKnight, -300);
    REQUIRE(captureHistory.get(board, takeKnight) == -300);
    REQUIRE(captureHistory.get(board, takePawn) == 400);
}

TEST_CASE("CaptureHistory: Ignoring quiet moves", "[CaptureHistory]")
{
    CaptureHistory captureHistory;

    const auto board = parsing::FenParser::parse("4k3/8/8/1n1p4/8/2N5/8/4K3 w - - 0 1").value();
    const Move quietMove = Move::create(C3, E4, false);

    captureHistory.update(board, quietMove, 400);

    /* the same knight capturing on e4 would share the target square - must still be empty */
    REQUIRE(captureHistory.get(board, Move::create(C3, D5, true)) == 0);
}

TEST_CASE("CaptureHistory: En passant captures a pawn", "[CaptureHistory]")
{
    CaptureHistory captureHistory;

    /* black just played d7d5 - white pawn on e5 can capture en passant on d6 */
    const auto board = parsing::FenParser::parse("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1").value();
    const Move enPassant = Move::createEnPessant(E5, D6, false);

    captureHistory.update(board, enPassant, 250);
    REQUIRE(captureHistory.get(board, enPassant) == 250);
}

TEST_CASE("CaptureHistory: Reset functionality", "[CaptureHistory]")
{
    CaptureHistory captureHistory;

    const auto board = parsing::FenParser::parse("4k3/8/8/1n1p4/8/2N5/8/4K3 w - - 0 1").value();
    const Move takePawn = Move::create(C3, D5, true);

    captureHistory.update(board, takePawn, 400);
    captureHistory.reset();
    REQUIRE(captureHistory.get(board, takePawn) == 0);
}
