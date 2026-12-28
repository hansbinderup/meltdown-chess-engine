#include "core/bit_board.h"
#include "movegen/move_types.h"
#include "parsing/fen_parser.h"
#include "search/move_picker.h"
#include "search/pawn_history.h"
#include "search/search_tables.h"

#include <catch2/catch_test_macros.hpp>
#include <memory>

using namespace search;
using namespace movegen;

static BitBoard parseBoard(std::string_view fen)
{
    const auto board = parsing::FenParser::parse(fen);
    REQUIRE(board.has_value());
    return board.value();
}

TEST_CASE("PawnHistory: Entries follow the pawn structure", "[PawnHistory]")
{
    const auto board = parseBoard("r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3");

    SECTION("Pieces other than pawns don't change the entry")
    {
        const auto otherPieces = parseBoard("rnbqkb1r/pppp1ppp/5n2/4p3/4P3/2N5/PPPP1PPP/R1BQKBNR w KQkq - 2 3");
        REQUIRE(PawnHistory::index(board) == PawnHistory::index(otherPieces));
    }

    SECTION("Moving a pawn changes the entry")
    {
        const auto pawnMoved = parseBoard("r1bqkbnr/pppp1ppp/2n5/4p3/3PP3/5N2/PPP2PPP/RNBQKB1R b KQkq - 0 3");
        REQUIRE(PawnHistory::index(board) != PawnHistory::index(pawnMoved));
    }

    SECTION("Swapping the colours of the pawns changes the entry")
    {
        const auto swapped = parseBoard("4k3/8/8/4P3/4p3/8/8/4K3 w - - 0 1");
        const auto original = parseBoard("4k3/8/8/4p3/4P3/8/8/4K3 w - - 0 1");
        REQUIRE(PawnHistory::index(swapped) != PawnHistory::index(original));
    }
}

TEST_CASE("PawnHistory: Updates stay within the pawn structure", "[PawnHistory]")
{
    auto pawnHistory = std::make_unique<PawnHistory>();

    const auto board = parseBoard("r1bqkbnr/pppp1ppp/2n5/4p3/4P3/5N2/PPPP1PPP/RNBQKB1R w KQkq - 2 3");
    const auto otherStructure = parseBoard("r1bqkbnr/pppp1ppp/2n5/4p3/3PP3/5N2/PPP2PPP/RNBQKB1R b KQkq - 0 3");

    applyHistoryBonus(pawnHistory->getEntry(board)[WhiteBishop][B5], 500);
    REQUIRE(pawnHistory->getEntry(board)[WhiteBishop][B5] == 500);
    REQUIRE(pawnHistory->getEntry(board)[WhiteBishop][C4] == 0);
    REQUIRE(pawnHistory->getEntry(board)[WhiteKnight][B5] == 0);
    REQUIRE(pawnHistory->getEntry(otherStructure)[WhiteBishop][B5] == 0);

    pawnHistory->reset();
    REQUIRE(pawnHistory->getEntry(board)[WhiteBishop][B5] == 0);
}

TEST_CASE("PawnHistory: Quiet moves are ordered by pawn history", "[PawnHistory]")
{
    /* no captures available - all moves are quiet */
    const auto board = parseBoard("r1bqkbnr/pppp1ppp/2n5/4p3/4P3/3P4/PPP2PPP/RNBQKBNR w KQkq - 1 3");
    auto searchTables = std::make_unique<SearchTables>();

    applyHistoryBonus(searchTables->getPawnHistoryEntry(board)[WhiteBishop][G5], 1000);

    MovePicker<MovePseudoLegal> picker { *searchTables, 0, PickerPhase::GenerateMoves };
    const auto move = picker.pickNextMove(board);

    REQUIRE(move.has_value());
    REQUIRE(move->fromPos() == C1);
    REQUIRE(move->toPos() == G5);
}
