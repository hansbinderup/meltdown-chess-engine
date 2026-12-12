#include "evaluation/static_evaluation.h"
#include "parsing/fen_parser.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

#define private public
#include "evaluation/evaluator.h"

using namespace search;
using namespace evaluation;

constexpr auto getPiece(const BitBoard& board, movegen::Move move)
{
    return board.getAttackerAtSquare(move.fromSquare(), board.player);
}

/* mirrors the position vertically and swaps the colors (and side to move)
 * the static evaluation is from the side to move, so it should be the same for both positions
 * NOTE: castling rights and en passant are dropped - they don't affect the static evaluation
 *       the fen must contain all fields when move clocks are given */
static std::string mirrorFen(std::string_view fen)
{
    const auto piecesEnd = fen.find(' ');
    const std::string_view pieces = fen.substr(0, piecesEnd);
    const char player = fen.at(piecesEnd + 1);

    std::vector<std::string> ranks;
    size_t start = 0;
    while (start <= pieces.size()) {
        const auto end = std::min(pieces.find('/', start), pieces.size());
        std::string rank(pieces.substr(start, end - start));
        for (auto& c : rank) {
            c = std::isupper(c) ? std::tolower(c) : std::toupper(c);
        }
        ranks.push_back(rank);
        start = end + 1;
    }

    std::string result;
    for (auto it = ranks.rbegin(); it != ranks.rend(); ++it) {
        result += *it;
        result += it + 1 != ranks.rend() ? "/" : "";
    }

    result += player == 'w' ? " b - -" : " w - -";

    /* keep the move clocks - the evaluation is scaled by the fifty move rule */
    size_t fields = piecesEnd;
    for (int i = 0; i < 3 && fields != std::string_view::npos; i++) {
        fields = fen.find(' ', fields + 1);
    }
    if (fields != std::string_view::npos) {
        result += fen.substr(fields);
    }

    return result;
}

TEST_CASE("Scoring", "[scoring]")
{
    core::TranspositionTable::setSizeMb(16);
    StaticEvaluation staticEval {};

    SECTION("Test flipped score")
    {
        SECTION("Test start position")
        {
            auto boardW = parsing::FenParser::parse(s_startPosFen);
            auto boardB = parsing::FenParser::parse(s_startPosFen);

            REQUIRE(boardW.has_value());
            REQUIRE(boardB.has_value());

            boardB->player = PlayerBlack; /* flip side */

            REQUIRE(staticEval.get(*boardW) == staticEval.get(*boardB));
        }

        SECTION("Position 1")
        {
            const auto boardW = parsing::FenParser::parse("1k1r3q/1ppn3p/p4b2/4p3/8/P2N2P1/1PP1R1BP/2K1Q3 w");
            const auto boardB = parsing::FenParser::parse("2k1q3/1pp1r1bp/p2n2p1/8/4P3/P4B2/1PPN3P/1K1R3Q b");

            REQUIRE(boardW.has_value());
            REQUIRE(boardB.has_value());

            REQUIRE(staticEval.get(*boardW) == staticEval.get(*boardB));
        }

        SECTION("Mirrored king attacks")
        {
            /* positions with pieces attacking the king - covers the king safety terms */
            const auto fens = std::to_array<std::string_view>({
                "r1bq1rk1/ppp2ppp/2n2n2/3pp1B1/1bPP4/2N1PN2/PP3PPP/R2QKB1R w KQ - 0 7",
                "r4rk1/pp3ppp/2p5/4q3/2B1n1b1/2N5/PPPQ1PPP/R3R1K1 b - - 0 14",
                "6k1/5ppp/8/8/8/5N2/1Q3PPP/2r3K1 w - - 0 30",
                "r1b2rk1/pp1n1ppp/2pBp3/q7/2BP4/2N2Q2/PPP2PPP/R3K2R w KQ - 2 11",
                "2kr3r/ppp2ppp/2n5/2b1p3/4P1nq/2NP1N2/PPP1BPPP/R1BQ1RK1 w - - 0 10",
                "rnb1k2r/pppp1ppp/5n2/2b1p3/2B1P2q/2N2N2/PPPP1PPP/R1BQK2R w KQkq - 6 5",
                "1k5r/pp3p1p/2p3p1/6P1/7P/8/PPP5/1K1R4 b - - 0 25",
                "6k1/5p1p/6pP/8/8/8/PP3PP1/K7 w - - 0 40",
            });

            for (const auto fen : fens) {
                const auto board = parsing::FenParser::parse(fen);
                const auto mirrored = parsing::FenParser::parse(mirrorFen(fen));

                REQUIRE(board.has_value());
                REQUIRE(mirrored.has_value());

                REQUIRE(staticEval.get(*board) == staticEval.get(*mirrored));
            }
        }
    }

    SECTION("Test eg scale factors")
    {
        /* the strong side is the side the eg score favors */
        constexpr TermScore whiteStrong(0, 100);
        constexpr TermScore blackStrong(0, -100);

        struct ScaleTest {
            std::string_view fen;
            uint8_t scaleFactor;
        };

        const auto tests = std::to_array<ScaleTest>({
            /* opposite colored bishops with more pieces: king, rook, knight, bishop and three pawns */
            { "4k3/pp1n1b2/2p1r3/8/8/2P1R3/PP1N1B2/4K3 w - - 0 1", ScaleFactor::ScbBase + 7 * ScaleFactor::ScbPieceBonus },
            /* same colored bishops are not scaled */
            { "4k3/pp1nb3/2p1r3/8/8/2P1R3/PP1N1B2/4K3 w - - 0 1", ScaleFactor::BaseScale + 3 * ScaleFactor::PawnBonus },
            /* opposite colored bishops with many pieces are only slightly scaled: twelve pieces */
            { "r2qk2r/pp1n1bpp/2p1p3/8/8/2P1P3/PP1N1BPP/R2QK2R w - - 0 1", ScaleFactor::ScbBase + 12 * ScaleFactor::ScbPieceBonus },
            /* opposite colored bishops with (almost) all pieces are not scaled: fourteen pieces */
            { "r2qk2r/pppn1bpp/4pn2/8/3P4/4PN2/PPPN1BPP/R2QK2R w - - 0 1", ScaleFactor::Normal },
            /* rook endgame, all pawns on one flank and the weak king next to its pawns */
            { "8/5pk1/6p1/8/5PKP/6P1/4R3/r7 w - - 0 1", ScaleFactor::RookOneFlank },
            /* rook endgame, two pawns up */
            { "8/5pk1/8/8/5PKP/6P1/4R3/r7 w - - 0 1", ScaleFactor::BaseScale + 3 * ScaleFactor::PawnBonus },
            /* rook endgame, pawns on both flanks */
            { "8/5pk1/6p1/8/5PK1/6P1/P3R3/r7 w - - 0 1", ScaleFactor::BaseScale + 3 * ScaleFactor::PawnBonus },
            /* rook endgame, weak king away from its pawns */
            { "8/5p2/6p1/8/5PKP/6P1/1k2R3/r7 w - - 0 1", ScaleFactor::BaseScale + 3 * ScaleFactor::PawnBonus },
            /* rook vs bishop */
            { "8/8/4k3/8/3b4/8/3RK3/8 w - - 0 1", ScaleFactor::NoPawnsMinorLead },
            /* rook vs bishop and pawn */
            { "8/5p2/4k3/8/3b4/8/3RK3/8 w - - 0 1", ScaleFactor::NoPawnsMinorLead },
            /* rook and bishop vs rook */
            { "8/8/4k3/8/3r4/8/3RKB2/8 w - - 0 1", ScaleFactor::NoPawnsSmallLead },
            /* queen vs rook is not scaled */
            { "8/8/4k3/8/3r4/8/3QK3/8 w - - 0 1", ScaleFactor::BaseScale },
            /* two knights vs a lone king */
            { "8/8/4k3/8/8/8/2NNK3/8 w - - 0 1", ScaleFactor::Draw },
            /* two knights vs king and pawn is not scaled */
            { "8/4p3/4k3/8/8/8/2NNK3/8 w - - 0 1", ScaleFactor::BaseScale },
        });

        for (const auto& test : tests) {
            const auto board = parsing::FenParser::parse(test.fen);
            const auto mirrored = parsing::FenParser::parse(mirrorFen(test.fen));

            REQUIRE(board.has_value());
            REQUIRE(mirrored.has_value());

            INFO(test.fen);
            REQUIRE(StaticEvaluation::computeEgScaleFactor(*board, whiteStrong) == test.scaleFactor);
            REQUIRE(StaticEvaluation::computeEgScaleFactor(*mirrored, blackStrong) == test.scaleFactor);
        }
    }

    SECTION("Test move ordering")
    {
        evaluation::Evaluator s_evaluator;
        s_evaluator.reset();

        SECTION("Test capture moves only")
        {
            const auto board = parsing::FenParser::parse("1k6/8/8/4q3/3P4/8/n5n1/R6K w - - 0 0");
            REQUIRE(board.has_value());

            movegen::ValidMoves results {};
            SearchTables searchTables {};
            MovePicker<movegen::MoveCapture> picker { searchTables, 0, PickerPhase::GenerateMoves };

            while (const auto moveOpt = picker.pickNextMove(*board)) {
                results.addMove(moveOpt.value());
            }

            REQUIRE(results.count() == 3);
            REQUIRE(getPiece(*board, results[0]) == WhitePawn);
            REQUIRE(getPiece(*board, results[1]) == WhiteKing);
            REQUIRE(getPiece(*board, results[2]) == WhiteRook);

            const auto move = s_evaluator.getBestMove(board.value(), 4);
            REQUIRE(getPiece(*board, move) == WhitePawn);
        }

        SECTION("Test capture and evasion moves")
        {
            const auto board = parsing::FenParser::parse("1k6/6p1/7Q/4q3/3P4/8/n5n1/R6K w - - 0 0");
            REQUIRE(board.has_value());

            movegen::ValidMoves results {};
            SearchTables searchTables {};
            MovePicker<movegen::MovePseudoLegal> picker { searchTables, 0, PickerPhase::GenerateMoves };

            while (const auto moveOpt = picker.pickNextMove(*board)) {
                results.addMove(moveOpt.value());
            }

            REQUIRE(getPiece(*board, results[0]) == WhitePawn);
            REQUIRE(getPiece(*board, results[1]) == WhiteKing);
            REQUIRE(getPiece(*board, results[2]) == WhiteRook);

            const auto move = s_evaluator.getBestMove(board.value(), 4);
            REQUIRE(getPiece(*board, move) == WhiteQueen); // evading attack + checking king = better move!
        }
    }
}
