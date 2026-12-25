#include "tools/datagen.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>

TEST_CASE("Datagen: FEN round trip", "[datagen]")
{
    const auto fens = std::to_array<std::string_view>({
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/2pb1ppp/2pp1q2/p7/1nP1B3/1P2P3/P2N1PPP/R2QK2R w KQkq - 0 14",
        "rnbqkbnr/ppp1pppp/8/3pP3/8/8/PPPP1PPP/RNBQKBNR w Kq d6 0 3",
        "8/8/1p2k1p1/3p3p/1p1P1P1P/1P2PK2/8/8 w - - 3 54",
        "4q1bk/6b1/7p/p1p4p/PNPpP2P/KN4P1/3Q4/4R3 b - - 0 37",
    });

    for (const auto fen : fens) {
        const auto board = parsing::FenParser::parse(fen);
        REQUIRE(board.has_value());
        REQUIRE(parsing::toFen(*board) == fen);
    }
}

TEST_CASE("Datagen: Config parsing", "[datagen]")
{
    tools::DatagenConfig config;

    REQUIRE_FALSE(config.parse("games=10").has_value());
    REQUIRE_FALSE(config.parse("nodes=2000").has_value());
    REQUIRE_FALSE(config.parse("output=out.book").has_value());

    REQUIRE(config.games == 10);
    REQUIRE(config.minNodes == 2000);
    REQUIRE(config.maxNodes == 2000);
    REQUIRE(config.output == "out.book");

    REQUIRE_FALSE(config.parse("frc=25").has_value());
    REQUIRE_FALSE(config.parse("dfrc=50").has_value());
    REQUIRE(config.frcPercent == 25);
    REQUIRE(config.dfrcPercent == 50);
    REQUIRE(config.parse("frc=101").has_value());

    REQUIRE(config.phaseBalancePercent == 100);
    REQUIRE_FALSE(config.parse("balance=0").has_value());
    REQUIRE(config.phaseBalancePercent == 0);
    REQUIRE(config.parse("balance=101").has_value());

    REQUIRE(config.drawKeepPercent == 100);
    REQUIRE_FALSE(config.parse("drawkeep=75").has_value());
    REQUIRE(config.drawKeepPercent == 75);
    REQUIRE(config.parse("drawkeep=101").has_value());

    REQUIRE(config.maxDrawPercent == 20);
    REQUIRE_FALSE(config.parse("drawshare=100").has_value());
    REQUIRE(config.maxDrawPercent == 100);
    REQUIRE(config.parse("drawshare=101").has_value());

    REQUIRE(config.minRecordPly == 16);
    REQUIRE_FALSE(config.parse("minply=0").has_value());
    REQUIRE(config.minRecordPly == 0);

    REQUIRE_FALSE(config.parse("sidenodes=1").has_value());
    REQUIRE(config.nodesPerSide);
    REQUIRE(config.parse("sidenodes=2").has_value());
    REQUIRE_FALSE(config.parse("winscore=600").has_value());
    REQUIRE(config.winScore == 600);
    REQUIRE(config.parse("winscore=100000").has_value());

    REQUIRE(config.parse("games").has_value());
    REQUIRE(config.parse("games=abc").has_value());
    REQUIRE(config.parse("unknown=1").has_value());
}

namespace {

void generateGames(uint64_t games, uint8_t frcPercent, uint8_t dfrcPercent, uint8_t phaseBalancePercent = 100)
{
    const std::string output = "test_datagen_output.book";
    std::remove(output.c_str());

    tools::DatagenConfig config;
    config.output = output;
    config.games = games;
    config.minNodes = config.maxNodes = 500;
    config.hashMb = 1;
    config.frcPercent = frcPercent;
    config.dfrcPercent = dfrcPercent;
    config.phaseBalancePercent = phaseBalancePercent;

    /* the draw share limit can write nothing for a single drawn game - this tests the output, not the balancing */
    config.maxDrawPercent = 100;

    REQUIRE(tools::Datagen::run(config) == 0);

    std::ifstream file(output);
    std::string line;
    size_t lines = 0;
    while (std::getline(file, line)) {
        lines++;

        const auto board = parsing::FenParser::parse(line);
        REQUIRE(board.has_value());
        REQUIRE_FALSE(core::isKingAttacked(*board));
        REQUIRE((line.find("[1.0]") != std::string::npos || line.find("[0.5]") != std::string::npos || line.find("[0.0]") != std::string::npos));
    }

    REQUIRE(lines > 0);
    REQUIRE(lines <= config.positionsPerGame * games);

    std::remove(output.c_str());

    /* restore the standard castling setup for other tests */
    REQUIRE(parsing::FenParser::parse(s_startPosFen).has_value());
}

}

TEST_CASE("Datagen: Generate a game", "[datagen]")
{
    generateGames(1, 0, 0);
}

TEST_CASE("Datagen: Generate Chess960 games", "[datagen]")
{
    /* every game starts from a Chess960 position, half of them with different setups for white and black */
    generateGames(2, 100, 50);
}

TEST_CASE("Datagen: Generate games without phase balancing", "[datagen]")
{
    generateGames(2, 0, 0, 0);
}
