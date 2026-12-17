
#include "core/bit_board.h"
#include "core/move_handling.h"
#include "parsing/fen_parser.h"
#include <catch2/catch_test_macros.hpp>

constexpr uint8_t s_defaultSearchDepth = 3;

/* the combined boards are updated incrementally - they must match the per colour boards */
void requireCombinedBoards(const BitBoard& board)
{
    uint64_t white = 0;
    uint64_t black = 0;

    for (const auto type : magic_enum::enum_values<ColorlessPiece>()) {
        const uint64_t ours = board.pieces(static_cast<Piece>(type));
        const uint64_t theirs = board.pieces(static_cast<Piece>(type + magic_enum::enum_count<ColorlessPiece>()));

        REQUIRE((ours & theirs) == 0);
        REQUIRE(board.pieces(type, PlayerWhite) == ours);
        REQUIRE(board.pieces(type, PlayerBlack) == theirs);
        REQUIRE(board.pieces(type) == (ours | theirs));

        white |= ours;
        black |= theirs;
    }

    REQUIRE(board.occupation(White) == white);
    REQUIRE(board.occupation(Black) == black);
    REQUIRE(board.occupation(Both) == (white | black));
}

void testAllMoves(const BitBoard& board, uint8_t depth = s_defaultSearchDepth)
{
    REQUIRE(board.hash == core::generateHash(board));
    REQUIRE(board.kpHash == core::generateKingPawnHash(board));
    REQUIRE(board.materialHash == core::generateMaterialHash(board));
    requireCombinedBoards(board);

    movegen::ValidMoves moves;
    core::getAllMoves<movegen::MovePseudoLegal>(board, moves);
    for (const auto& move : moves) {
        const auto newBoard = core::performMove(board, move);

        /* don't end up in positions where eg king is gone */
        if (core::isKingAttacked(newBoard, board.player)) {
            continue;
        }

        REQUIRE(newBoard.hash == core::generateHash(newBoard));
        REQUIRE(newBoard.kpHash == core::generateKingPawnHash(newBoard));
        REQUIRE(newBoard.materialHash == core::generateMaterialHash(newBoard));
        requireCombinedBoards(newBoard);

        if (depth != 0) {
            testAllMoves(newBoard, depth - 1);
        }
    }
}

TEST_CASE("Movegen Hashing", "[movegen]")
{
    core::TranspositionTable::setSizeMb(16);

    SECTION("Test from start position")
    {
        const auto board = parsing::FenParser::parse(s_startPosFen);
        REQUIRE(board.has_value());

        /* go to depth 4 to capture enpessant moves */
        testAllMoves(board.value(), 4);
    }

    SECTION("Test from tricky castle position")
    {
        const auto board = parsing::FenParser::parse("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 0");
        REQUIRE(board.has_value());

        testAllMoves(board.value());
    }

    SECTION("Test from Chess960 castle positions")
    {
        for (const auto fen : { "rk4r1/pppppppp/8/8/8/8/PPPPPPPP/RK4R1 w GAga - 0 1", "1r2k1r1/8/8/8/8/8/8/R3K2R b KQgb - 0 1", "7k/8/8/8/8/8/8/2RK4 w C - 0 1" }) {
            const auto board = parsing::FenParser::parse(fen);
            REQUIRE(board.has_value());

            testAllMoves(board.value());
        }

        REQUIRE(parsing::FenParser::parse(s_startPosFen).has_value());
    }

    SECTION("Test from promotion position")
    {
        const auto board = parsing::FenParser::parse("3k2n1/PP4PP/2P2P2/8/8/1p6/p6p/1N1K4 w - - 0 0");
        REQUIRE(board.has_value());

        testAllMoves(board.value());
    }
}
