#pragma once

#include "core/bit_board.h"
#include "core/castling.h"
#include "parsing/piece_parsing.h"

#include <bit>
#include <string>

namespace parsing {

enum class CastlingNotation : uint8_t {
    XFen, /* KQkq - file letters only for inner rooks (Chess960). Equal to standard FEN for standard chess */
    Shredder, /* file letters of the castling rooks, eg. HAha */
};

namespace {

constexpr char castlingChar(const BitBoard& board, CastleType castle, CastlingNotation notation)
{
    const uint8_t index = core::castleIndex(castle);
    const bool isWhite = castle == CastleWhiteKingSide || castle == CastleWhiteQueenSide;
    const bool kingSide = castle == CastleWhiteKingSide || castle == CastleBlackKingSide;

    const BoardPosition rookPos = core::s_castling.rookFrom[index];
    const char fileChar = static_cast<char>((isWhite ? 'A' : 'a') + (rookPos % 8));

    if (notation == CastlingNotation::Shredder) {
        return fileChar;
    }

    /* X-FEN: K/Q if the castling rook is the outermost rook on that side of the king */
    const uint64_t backRank = isWhite ? s_row1Mask : s_row8Mask;
    const uint64_t king = utils::positionToSquare(core::s_castling.kingFrom[index]);
    const uint64_t rooks = board.pieces[isWhite ? WhiteRook : BlackRook] & backRank;

    const uint64_t sideRooks = kingSide ? (rooks & ~((king << 1) - 1)) : (rooks & (king - 1));
    const BoardPosition outermost = kingSide
        ? intToBoardPosition(63 - std::countl_zero(sideRooks))
        : utils::lsbToPosition(sideRooks);

    if (sideRooks != 0 && outermost == rookPos) {
        const char c = kingSide ? 'K' : 'Q';
        return isWhite ? c : static_cast<char>(c - 'A' + 'a');
    }

    return fileChar;
}

}

/* creates the FEN string of the position - castling uses the castling setup of the current game */
inline std::string toFen(const BitBoard& board, CastlingNotation notation = CastlingNotation::XFen)
{
    std::string fen;
    fen.reserve(90);

    for (int row = 7; row >= 0; row--) {
        uint8_t empty = 0;
        for (int column = 0; column < 8; column++) {
            const uint64_t square = 1ULL << (row * 8 + column);
            auto piece = board.getAttackerAtSquare<PlayerWhite>(square);
            if (!piece.has_value()) {
                piece = board.getAttackerAtSquare<PlayerBlack>(square);
            }

            if (piece.has_value()) {
                if (empty > 0) {
                    fen += static_cast<char>('0' + empty);
                    empty = 0;
                }
                fen += pieceToChar(piece.value());
            } else {
                empty++;
            }
        }

        if (empty > 0) {
            fen += static_cast<char>('0' + empty);
        }

        if (row > 0) {
            fen += '/';
        }
    }

    fen += board.player == PlayerWhite ? " w " : " b ";

    if (board.castlingRights == 0) {
        fen += '-';
    } else {
        for (const auto castle : core::s_castleTypes) {
            if (board.castlingRights & castle) {
                fen += castlingChar(board, castle, notation);
            }
        }
    }

    fen += ' ';
    if (board.enPessant.has_value()) {
        fen += static_cast<char>('a' + (board.enPessant.value() % 8));
        fen += static_cast<char>('1' + (board.enPessant.value() / 8));
    } else {
        fen += '-';
    }

    fen += ' ';
    fen += std::to_string(board.halfMoves);
    fen += ' ';
    fen += std::to_string(board.fullMoves);

    return fen;
}

}
