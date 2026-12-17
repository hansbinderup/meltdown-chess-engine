#include "core/bit_board.h"
#include "core/move_handling.h"
#include "evaluation/psqt.h"
#include "parsing/fen_parser.h"
#include <catch2/catch_test_macros.hpp>
#include <string_view>

namespace {

/* the incremental king relative piece-square sums must match a full refresh */
void requirePsqtUpToDate(const BitBoard& board)
{
    BitBoard refreshed = board;
    evaluation::refreshPsqt(refreshed);

    REQUIRE(board.psqtBuckets == refreshed.psqtBuckets);
    REQUIRE(board.psqtTheirBuckets == refreshed.psqtTheirBuckets);
    REQUIRE(board.psqt[PlayerWhite].value == refreshed.psqt[PlayerWhite].value);
    REQUIRE(board.psqt[PlayerBlack].value == refreshed.psqt[PlayerBlack].value);
}

void testAllMoves(const BitBoard& board, uint8_t depth)
{
    requirePsqtUpToDate(board);

    movegen::ValidMoves moves;
    core::getAllMoves<movegen::MovePseudoLegal>(board, moves);
    for (const auto& move : moves) {
        const auto newBoard = core::performMove(board, move);

        if (core::isKingAttacked(newBoard, board.player)) {
            continue;
        }

        if (depth > 1) {
            testAllMoves(newBoard, depth - 1);
        } else {
            requirePsqtUpToDate(newBoard);
        }
    }
}

}

TEST_CASE("Incremental piece-square tables", "[evaluation]")
{
    core::TranspositionTable::setSizeMb(16);

    /* castling (both sides and Chess960), en passant, promotions and kings walking across buckets */
    for (const std::string_view fen : std::initializer_list<std::string_view> {
             s_startPosFen,
             "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 0",
             "rnbqkbnr/ppp1p1pp/8/3pPp2/8/8/PPPP1PPP/RNBQKBNR w KQkq f6 0 3",
             "8/P1k5/8/8/8/8/1K4p1/8 w - - 0 1",
             "4k3/1P6/8/3K4/8/8/6p1/8 b - - 0 1",
             "rk4r1/pppppppp/8/8/8/8/PPPPPPPP/RK4R1 w GAga - 0 1",
         }) {
        const auto board = parsing::FenParser::parse(fen);
        REQUIRE(board.has_value());

        testAllMoves(board.value(), 3);
    }
}
