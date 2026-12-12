#include "parsing/fen_parser.h"
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <string_view>

#define private public
#include <tools/perft.h>

/* results found here: https://www.chessprogramming.org/Perft_Results */

using namespace tools;

TEST_CASE("Perft", "[perft]")
{
    core::TranspositionTable::setSizeMb(16);

    SECTION("Test perft from start position")
    {
        const auto board = parsing::FenParser::parse(s_startPosFen);
        REQUIRE(board.has_value());

        Perft::run(board.value(), 5);
        REQUIRE(Perft::s_nodes == 4865609);
        REQUIRE(Perft::s_captures == 82719);
        REQUIRE(Perft::s_enPessants == 258);
        REQUIRE(Perft::s_promotions == 0);
        REQUIRE(Perft::s_castles == 0);
        REQUIRE(Perft::s_checks == 27351);
        REQUIRE(Perft::s_checkMates == 8);
    }

    SECTION("Test perft from tricky position (Kiwipete)")
    {
        const auto fenBoard = parsing::FenParser::parse("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 0");
        REQUIRE(fenBoard.has_value());

        Perft::run(fenBoard.value(), 4);
        REQUIRE(Perft::s_nodes == 4085603);
        REQUIRE(Perft::s_captures == 757163);
        REQUIRE(Perft::s_enPessants == 1929);
        REQUIRE(Perft::s_promotions == 15172);
        REQUIRE(Perft::s_castles == 128013);
        REQUIRE(Perft::s_checks == 25523);
        REQUIRE(Perft::s_checkMates == 1);
    }

    SECTION("Test perft from Chess960 positions")
    {
        /* positions from https://www.chessprogramming.org/Chess960_Perft_Results and edge cases
         * all results are cross-checked with python-chess */
        struct Chess960Perft {
            std::string_view fen;
            uint8_t depth;
            uint64_t nodes;
        };

        constexpr auto positions = std::to_array<Chess960Perft>({
            { "bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w HFhf - 2 9", 5, 8146062 },
            { "2nnrbkr/p1qppppp/8/1ppb4/6PP/3PP3/PPP2P2/BQNNRBKR w HEhe - 1 9", 5, 16253601 },
            { "b1q1rrkb/pppppppp/3nn3/8/P7/1PPP4/4PPPP/BQNNRKRB w GE - 1 9", 4, 273318 },
            { "qbbnnrkr/2pp2pp/p7/1p2pp2/8/P3PP2/1PPP1KPP/QBBNNR1R w hf - 0 9", 4, 382958 },
            { "1nbbnrkr/p1p1ppp1/3p4/1p3P1p/3Pq2P/8/PPP1P1P1/QNBBNRKR w HFhf - 0 9", 4, 1171749 },
            { "qnbnr1kr/ppp1b1pp/4p3/3p1p2/8/2NPP3/PPP1BPPP/QNB1R1KR w HEhe - 1 9", 4, 824055 },
            { "q1bnrkr1/ppppp2p/2n2p2/4b1p1/2NP4/8/PPP1PPPP/QNB1RRKB w ge - 1 9", 4, 732757 },

            /* edge cases: king doesn't move, rook starts on the king destination, king and rook swap squares,
             * castling rook blocking a check on the king destination, mixed X-FEN and Shredder-FEN */
            { "rk4r1/pppppppp/8/8/8/8/PPPPPPPP/RK4R1 w GAga - 0 1", 4, 316079 },
            { "7k/8/8/8/8/8/8/2RK4 w C - 0 1", 4, 3591 },
            { "4k3/8/8/8/8/8/8/rR2K3 w B - 0 1", 4, 21690 },
            { "1r2k1r1/8/8/8/8/8/8/R3K2R b KQgb - 0 1", 4, 358424 },
        });

        for (const auto& position : positions) {
            const auto board = parsing::FenParser::parse(position.fen);
            REQUIRE(board.has_value());

            Perft::run(board.value(), position.depth);
            INFO(position.fen);
            REQUIRE(Perft::s_nodes == position.nodes);
        }

        /* restore the standard castling setup for other tests */
        REQUIRE(parsing::FenParser::parse(s_startPosFen).has_value());
    }
}
