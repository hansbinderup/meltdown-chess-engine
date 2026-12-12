#include "core/castling.h"
#include "core/move_handling.h"
#include "parsing/chess960.h"
#include "parsing/fen_parser.h"
#include "parsing/fen_writer.h"
#include "parsing/input_parsing.h"
#include "utils/formatters.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <set>
#include <string>
#include <string_view>
#include <thread>

namespace {

BitBoard parse(std::string_view fen)
{
    const auto board = parsing::FenParser::parse(fen);
    REQUIRE(board.has_value());
    return board.value();
}

std::string moveString(movegen::Move move)
{
    return fmt::format("{}", move);
}

/* restores standard chess for the following tests */
struct StandardChessGuard {
    ~StandardChessGuard()
    {
        core::s_chess960 = false;
        std::ignore = parsing::FenParser::parse(s_startPosFen);
    }
};

}

TEST_CASE("Chess960", "[chess960]")
{
    core::TranspositionTable::setSizeMb(16);
    StandardChessGuard guard;

    SECTION("Standard chess uses the standard castling setup")
    {
        parse("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 0");
        REQUIRE(core::s_castling.isStandard());

        /* masks must match the hard coded masks used before Chess960 support */
        const auto& config = core::s_castling;
        REQUIRE(config.emptyMask[core::castleIndex(CastleWhiteKingSide)] == 0x60ULL);
        REQUIRE(config.emptyMask[core::castleIndex(CastleWhiteQueenSide)] == 0xeULL);
        REQUIRE(config.safeMask[core::castleIndex(CastleWhiteKingSide)] == 0x70ULL);
        REQUIRE(config.safeMask[core::castleIndex(CastleWhiteQueenSide)] == 0x1cULL);
        REQUIRE(config.emptyMask[core::castleIndex(CastleBlackKingSide)] == 0x60ULL << s_eightRow);
        REQUIRE(config.emptyMask[core::castleIndex(CastleBlackQueenSide)] == 0xeULL << s_eightRow);
        REQUIRE(config.safeMask[core::castleIndex(CastleBlackKingSide)] == 0x70ULL << s_eightRow);
        REQUIRE(config.safeMask[core::castleIndex(CastleBlackQueenSide)] == 0x1cULL << s_eightRow);
        REQUIRE(config.rightsMask[E1] == (CastleWhiteKingSide | CastleWhiteQueenSide));
        REQUIRE(config.rightsMask[H8] == CastleBlackKingSide);
        REQUIRE(config.rightsMask[D4] == CastleNone);
    }

    SECTION("Shredder-FEN and X-FEN describe the same position")
    {
        const auto shredder = parse("bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w HFhf - 2 9");
        const auto shredderConfig = core::s_castling;
        const auto xfen = parse("bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w KQkq - 2 9");

        REQUIRE(shredder.hash == xfen.hash);
        REQUIRE(shredder.castlingRights == xfen.castlingRights);
        REQUIRE(shredderConfig.rookFrom == core::s_castling.rookFrom);
        REQUIRE(core::s_castling.rookFrom[core::castleIndex(CastleWhiteQueenSide)] == F1);
        REQUIRE(core::s_castling.kingFrom[core::castleIndex(CastleBlackKingSide)] == G8);
    }

    SECTION("X-FEN uses file letters for inner rooks")
    {
        /* white can castle with the inner b1 rook, not the outer a1 rook */
        const auto board = parse("4k3/8/8/8/8/8/8/RR2K3 w B - 0 1");
        REQUIRE(board.castlingRights == CastleWhiteQueenSide);
        REQUIRE(core::s_castling.rookFrom[core::castleIndex(CastleWhiteQueenSide)] == B1);
        REQUIRE(parsing::toFen(board) == "4k3/8/8/8/8/8/8/RR2K3 w B - 0 1");

        /* Q means the outermost rook */
        const auto outer = parse("4k3/8/8/8/8/8/8/RR2K3 w Q - 0 1");
        REQUIRE(core::s_castling.rookFrom[core::castleIndex(CastleWhiteQueenSide)] == A1);
        REQUIRE(parsing::toFen(outer) == "4k3/8/8/8/8/8/8/RR2K3 w Q - 0 1");
    }

    SECTION("Invalid castling rights are ignored")
    {
        REQUIRE(parse("4k3/8/8/8/8/8/8/4K3 w KQkq - 0 1").castlingRights == CastleNone);
        REQUIRE(parse("4k3/8/8/8/8/8/8/R3K3 w KQ - 0 1").castlingRights == CastleWhiteQueenSide);
        REQUIRE(parse("4k3/8/8/8/8/8/8/R3K3 w H - 0 1").castlingRights == CastleNone);
    }

    SECTION("FEN round trip")
    {
        for (const std::string_view fen : std::to_array<std::string_view>({ s_startPosFen,
                 "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
                 "rnbqkbnr/ppp1p1pp/8/3pPp2/8/8/PPPP1PPP/RNBQKBNR w KQkq f6 0 3",
                 "8/8/8/8/8/8/8/K6k b - - 12 70",
                 "bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w KQkq - 2 9",
                 "rk4r1/pppppppp/8/8/8/8/PPPPPPPP/RK4R1 w Kq - 0 1" })) {
            INFO(fen);
            REQUIRE(parsing::toFen(parse(fen)) == fen);
        }

        const auto board = parse("bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w KQkq - 2 9");
        REQUIRE(parsing::toFen(board, parsing::CastlingNotation::Shredder) == "bqnb1rkr/pp3ppp/3ppn2/2p5/5P2/P2P4/NPP1P1PP/BQ1BNRKR w HFhf - 2 9");

        REQUIRE(parsing::toFen(parse(s_startPosFen), parsing::CastlingNotation::Shredder) == "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w HAha - 0 1");
    }

    SECTION("UCI notation of castle moves")
    {
        /* king b1 with rooks a1 (queen side) and g1 (king side - the king destination) */
        const auto board = parse("rk4r1/pppppppp/8/8/8/8/PPPPPPPP/RK4R1 w GAga - 0 1");

        core::s_chess960 = true;
        const auto kingSide = parsing::moveFromString(board, "b1g1");
        const auto queenSide = parsing::moveFromString(board, "b1a1");
        REQUIRE(kingSide.has_value());
        REQUIRE(queenSide.has_value());
        REQUIRE(kingSide->isCastleMove());
        REQUIRE(queenSide->isCastleMove());
        REQUIRE(moveString(*kingSide) == "b1g1");
        REQUIRE(moveString(*queenSide) == "b1a1");

        /* the king destination is ambiguous in Chess960 - c1 is a normal king move */
        const auto kingMove = parsing::moveFromString(board, "b1c1");
        REQUIRE(kingMove.has_value());
        REQUIRE_FALSE(kingMove->isCastleMove());

        const auto castled = core::performMove(board, *kingSide);
        REQUIRE(parsing::toFen(castled) == "rk4r1/pppppppp/8/8/8/8/PPPPPPPP/R4RK1 b kq - 1 1");
        REQUIRE(castled.hash == core::generateHash(castled));
        REQUIRE(castled.kpHash == core::generateKingPawnHash(castled));

        const auto castledQueenSide = core::performMove(board, *queenSide);
        REQUIRE(parsing::toFen(castledQueenSide) == "rk4r1/pppppppp/8/8/8/8/PPPPPPPP/2KR2R1 b kq - 1 1");
    }

    SECTION("UCI notation of castle moves in standard chess")
    {
        const auto board = parse("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1");

        core::s_chess960 = false;
        const auto standard = parsing::moveFromString(board, "e1g1");
        REQUIRE(standard.has_value());
        REQUIRE(standard->isCastleMove());
        REQUIRE(moveString(*standard) == "e1g1");

        /* king takes rook is accepted as well */
        const auto kingTakesRook = parsing::moveFromString(board, "e1a1");
        REQUIRE(kingTakesRook.has_value());
        REQUIRE(kingTakesRook->isCastleMove());
        REQUIRE(moveString(*kingTakesRook) == "e1c1");

        core::s_chess960 = true;
        REQUIRE(moveString(*standard) == "e1h1");
        REQUIRE(parsing::moveFromString(board, "e1h1") == standard);
        REQUIRE_FALSE(parsing::moveFromString(board, "e1g1").has_value());
    }

    SECTION("The castling setup is per thread")
    {
        parse(s_startPosFen);

        /* eg. the tuner parses positions on all cores */
        std::thread([] {
            REQUIRE(parsing::FenParser::parse("rk4r1/pppppppp/8/8/8/8/PPPPPPPP/RK4R1 w GAga - 0 1").has_value());
            REQUIRE(core::s_castling.rookFrom[core::castleIndex(CastleWhiteKingSide)] == G1);
        }).join();

        REQUIRE(core::s_castling.isStandard());
    }

    SECTION("Start positions")
    {
        REQUIRE(parsing::chess960StartFen(parsing::s_chess960StandardIndex) == s_startPosFen);
        REQUIRE(parsing::chess960StartFen(0) == "bbqnnrkr/pppppppp/8/8/8/8/PPPPPPPP/BBQNNRKR w KQkq - 0 1");
        REQUIRE(parsing::chess960StartFen(959) == "rkrnnqbb/pppppppp/8/8/8/8/PPPPPPPP/RKRNNQBB w KQkq - 0 1");
        REQUIRE(parsing::chess960StartFen(0, 959) == "rkrnnqbb/pppppppp/8/8/8/8/PPPPPPPP/BBQNNRKR w KQkq - 0 1");

        std::set<std::string> fens;
        for (uint16_t i = 0; i < parsing::s_chess960Positions; i++) {
            const auto fen = parsing::chess960StartFen(i);
            fens.insert(fen);

            const auto board = parse(fen);
            REQUIRE(board.castlingRights == (CastleWhiteKingSide | CastleWhiteQueenSide | CastleBlackKingSide | CastleBlackQueenSide));
            REQUIRE(std::popcount(board.pieces[WhiteBishop] & s_lightSquares) == 1);
            REQUIRE(core::countLegalMoves(board) > 0);
            REQUIRE(parsing::toFen(board) == fen);
        }

        REQUIRE(fens.size() == parsing::s_chess960Positions);
    }
}
