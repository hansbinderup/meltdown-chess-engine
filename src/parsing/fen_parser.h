#pragma once

#include "parsing/input_parsing.h"
#include "parsing/piece_parsing.h"

#include "core/castling.h"
#include "evaluation/psqt.h"

#include <array>
#include <bit>
#include <optional>

namespace parsing {

class FenParser {
    enum Parts : uint8_t {
        PiecePlacement = 0,
        SideToMove,
        CastlingAbility,
        EnPassantTargetSquare,
        HalfMoveClock,
        FullMoveCounter,
    };

public:
    FenParser(const FenParser&) = delete;
    FenParser(FenParser&&) = delete;
    FenParser& operator=(const FenParser&) = delete;
    FenParser& operator=(FenParser&&) = delete;

    static inline std::optional<BitBoard> parse(std::string_view sv)
    {
        bool success { true };
        BitBoard board;
        CastlingSetup castling;

        for (const auto part : magic_enum::enum_values<Parts>()) {
            if (!success)
                break;

            auto input = sv_next_split(sv);
            if (!input.has_value()) {
                /* if there's no more words left or the next one is "moves" it means
                 * that we've received a partial FEN string.
                 * This can be alright, if we've already parsed PiecePlacement and SideToMove */
                if (sv == "moves" || sv.empty()) {
                    success &= part < SideToMove;
                    break;
                }

                /* there was no space found - the string might still not be empty though, so check for that first! */
                input = sv;
            }

            switch (part) {
            case Parts::PiecePlacement:
                success &= parsePiecePlacement(*input, board);
                break;
            case Parts::SideToMove:
                success &= parseSideToMove(*input, board);
                break;
            case Parts::CastlingAbility:
                success &= parseCastlingAbility(*input, board, castling);
                break;
            case Parts::EnPassantTargetSquare:
                success &= parseEnPassantTargetSquare(*input, board);
                break;
            case Parts::HalfMoveClock:
                success &= parseHalfMoveClock(*input, board);
                break;
            case Parts::FullMoveCounter:
                success &= parseFullMoveCounter(*input, board);
                break;
            }

            /* make sure to break out if we're dealing with the last piece of data */
            if (*input == sv) {
                break;
            }
        }

        /* fen can contain an en passant square that can't be captured
         * remove it, so the hash is equal to the same position reached by moves */
        if (board.enPessant.has_value()) {
            const Piece capturingPawn = board.player == PlayerWhite ? WhitePawn : BlackPawn;
            if (!core::canCaptureEnpessant(nextPlayer(board.player), board.enPessant.value(), board.pieces[capturingPawn])) {
                board.enPessant.reset();
            }
        }

        /* the castling setup is shared by the whole game - only update it for valid positions */
        if (success) {
            core::s_castling = core::CastlingConfig::create(castling.kingFrom, castling.rookFrom);
        }

        /* last thing to do - update hashes so they reflect the full board state */
        board.hash = core::generateHash(board);
        board.kpHash = core::generateKingPawnHash(board);
        evaluation::refreshPsqt(board);

        if (success)
            return board;

        fmt::println("Invalid FEN string");

        return std::nullopt;
    }

    static inline bool parsePiecePlacement(std::string_view input, BitBoard& board)
    {
        uint8_t row = 7;
        uint8_t column = 0;

        for (const auto c : input) {
            if (c == '/') {
                row--;
                column = 0;
            } else {
                if (row > 7 || column > 7) {
                    return false;
                }

                const auto piece = parsing::pieceFromChar(c);
                if (piece.has_value()) {
                    const auto pos = intToBoardPosition((row * 8) + column);
                    board.pieces[piece.value()] |= utils::positionToSquare(pos);
                    column++;
                } else {
                    const uint8_t skip = c - '0';
                    column += skip;
                }
            }
        }

        /* some pieces are missing - invalid fen string */
        if (!(row == 0 && column == 8)) {
            return false;
        }

        board.updateOccupation();

        board.attacks[PlayerWhite] = attackgen::getAllAttacks<PlayerWhite>(board);
        board.attacks[PlayerBlack] = attackgen::getAllAttacks<PlayerBlack>(board);

        return true;
    }

    static inline bool parseSideToMove(std::string_view input, BitBoard& board)
    {
        for (const auto c : input) {
            if (c == 'w') {
                board.player = PlayerWhite;
                return true;
            } else if (c == 'b') {
                board.player = PlayerBlack;
                return true;
            }
        }

        return false;
    }

    /* castling squares found while parsing - defaults to standard chess for castle types without rights */
    struct CastlingSetup {
        std::array<BoardPosition, 4> kingFrom = core::CastlingConfig::standard().kingFrom;
        std::array<BoardPosition, 4> rookFrom = core::CastlingConfig::standard().rookFrom;
    };

    /*
     * Supports standard FEN (KQkq), X-FEN and Shredder-FEN (Chess960):
     *   K/Q/k/q: castle with the outermost rook on that side of the king (X-FEN)
     *   A-H/a-h: castle with the rook on the given file (Shredder-FEN, or X-FEN for inner rooks)
     * Rights that don't match the position (no king or castling rook on the back rank) are ignored.
     */
    static inline bool parseCastlingAbility(std::string_view input, BitBoard& board, CastlingSetup& castling)
    {
        for (const auto c : input) {
            if (c == '-') {
                continue;
            }

            const bool isWhite = (c >= 'A' && c <= 'Z');
            const uint64_t backRank = isWhite ? s_row1Mask : s_row8Mask;
            const uint8_t rankOffset = isWhite ? 0 : s_eightRow;

            const uint64_t king = board.pieces[isWhite ? WhiteKing : BlackKing] & backRank;
            const uint64_t rooks = board.pieces[isWhite ? WhiteRook : BlackRook] & backRank;
            if (king == 0 || rooks == 0) {
                continue;
            }

            const BoardPosition kingPos = utils::lsbToPosition(king);
            const uint64_t kingSideRooks = rooks & ~((king << 1) - 1);
            const uint64_t queenSideRooks = rooks & (king - 1);

            std::optional<BoardPosition> rookPos;
            bool kingSide {};

            const char upper = isWhite ? c : static_cast<char>(c - 'a' + 'A');
            if (upper == 'K') {
                if (kingSideRooks) {
                    rookPos = intToBoardPosition(63 - std::countl_zero(kingSideRooks));
                }
                kingSide = true;
            } else if (upper == 'Q') {
                if (queenSideRooks) {
                    rookPos = utils::lsbToPosition(queenSideRooks);
                }
                kingSide = false;
            } else if (upper >= 'A' && upper <= 'H') {
                const auto pos = intToBoardPosition(rankOffset + (upper - 'A'));
                if (utils::positionToSquare(pos) & rooks) {
                    rookPos = pos;
                }
                kingSide = pos > kingPos;
            } else {
                /* unknown character - ignore it like before */
                continue;
            }

            if (!rookPos.has_value()) {
                continue;
            }

            const CastleType castle = isWhite
                ? (kingSide ? CastleWhiteKingSide : CastleWhiteQueenSide)
                : (kingSide ? CastleBlackKingSide : CastleBlackQueenSide);

            const uint8_t index = core::castleIndex(castle);
            castling.kingFrom[index] = kingPos;
            castling.rookFrom[index] = rookPos.value();
            board.castlingRights |= castle;
        }

        return true;
    }

    static inline bool parseEnPassantTargetSquare(std::string_view input, BitBoard& board)
    {
        if (input.size() == 0)
            return false;

        if (input.at(0) == '-') {
            board.enPessant.reset();
            return true;
        }

        if (input.size() < 2)
            return false;

        const uint8_t column = input.at(0) - 'a';
        const uint8_t row = input.at(1) - '1';
        const auto pos = intToBoardPosition((row * 8) + column);

        if (pos > 63) {
            return false;
        }

        board.enPessant = pos;
        return true;
    }

    static inline bool parseHalfMoveClock(std::string_view input, BitBoard& board)
    {
        if (const auto moveCounter = parsing::to_number(input)) {
            board.halfMoves = moveCounter.value();
            return true;
        }

        return false;
    }

    static inline bool parseFullMoveCounter(std::string_view input, BitBoard& board)
    {
        /* last entry - there might still be data in the string */
        if (const auto moveCounter = parsing::to_number(input)) {
            board.fullMoves = moveCounter.value();
            return true;
        }

        return false;
    }
};

}
