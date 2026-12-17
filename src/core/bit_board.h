#pragma once

#include "core/board_defs.h"
#include "magic_enum/magic_enum.hpp"
#include "utils/inline.h"
#include <array>
#include <cstdint>
#include <optional>

enum Occupation {
    White,
    Black,
    Both,
};

struct BitBoard {
    /* bitboard of one coloured piece, e.g. WhitePawn */
    MELTDOWN_ALWAYS_INLINE constexpr uint64_t pieces(Piece piece) const
    {
        return m_boards[piece];
    }

    /* bitboard of a piece type for both colours, e.g. all pawns */
    MELTDOWN_ALWAYS_INLINE constexpr uint64_t pieces(ColorlessPiece type) const
    {
        return m_boards[s_bothOffset + type];
    }

    MELTDOWN_ALWAYS_INLINE constexpr uint64_t pieces(ColorlessPiece type, Player player) const
    {
        return m_boards[(player * s_pieceTypes) + type];
    }

    MELTDOWN_ALWAYS_INLINE constexpr uint64_t occupation(Occupation side) const
    {
        return m_boards[s_occupationOffset + side];
    }

    MELTDOWN_ALWAYS_INLINE constexpr uint64_t occupation(Player player) const
    {
        return m_boards[s_occupationOffset + player];
    }

    /* the piece, both colours of its type and the occupation are updated together
     * NOTE: when pieces swap squares (Chess960 castling) clear both before setting either */
    MELTDOWN_ALWAYS_INLINE constexpr void setPiece(Piece piece, BoardPosition pos)
    {
        const uint64_t square = 1ULL << pos;
        const uint8_t side = piece >= BlackPawn;
        const uint8_t type = piece - (side * s_pieceTypes);

        m_boards[piece] |= square;
        m_boards[s_bothOffset + type] |= square;
        m_boards[s_occupationOffset + side] |= square;
        m_boards[s_occupationOffset + Both] |= square;
    }

    MELTDOWN_ALWAYS_INLINE constexpr void clearPiece(Piece piece, BoardPosition pos)
    {
        const uint64_t square = ~(1ULL << pos);
        const uint8_t side = piece >= BlackPawn;
        const uint8_t type = piece - (side * s_pieceTypes);

        m_boards[piece] &= square;
        m_boards[s_bothOffset + type] &= square;
        m_boards[s_occupationOffset + side] &= square;
        m_boards[s_occupationOffset + Both] &= square;
    }

    template<Player player>
    constexpr std::optional<Piece> getAttackerAtSquare(uint64_t square) const
    {
        if constexpr (player == PlayerWhite) {
            for (const auto piece : s_whitePieces) {
                if (square & pieces(piece)) {
                    return piece;
                }
            }
        } else {
            for (const auto piece : s_blackPieces) {
                if (square & pieces(piece)) {
                    return piece;
                }
            }
        }

        return std::nullopt;
    }

    // Helper: calling within loops will mean redundant colour checks
    constexpr std::optional<Piece> getAttackerAtSquare(uint64_t square, Player player) const
    {
        if (player == PlayerWhite)
            return getAttackerAtSquare<PlayerWhite>(square);
        else
            return getAttackerAtSquare<PlayerBlack>(square);
    }

    template<Player player>
    constexpr std::optional<Piece> getTargetAtSquare(uint64_t square) const
    {
        if constexpr (player == PlayerWhite) {
            for (const auto piece : s_blackPieces) {
                if (square & pieces(piece)) {
                    return piece;
                }
            }
        } else {
            for (const auto piece : s_whitePieces) {
                if (square & pieces(piece)) {
                    return piece;
                }
            }
        }

        return std::nullopt;
    }

    // Helper: calling within loops will mean redundant colour checks
    constexpr std::optional<Piece> getTargetAtSquare(uint64_t square, Player player) const
    {
        if (player == PlayerWhite)
            return getTargetAtSquare<PlayerWhite>(square);
        else
            return getTargetAtSquare<PlayerBlack>(square);
    }

    constexpr bool isQuietPosition() const
    {
        return (attacks[PlayerWhite] & occupation(PlayerBlack)) == 0 && (attacks[PlayerBlack] & occupation(PlayerWhite)) == 0;
    }

    /* this is a very primitive way of checking for zugzwang position
     * zugzwang is _very rare_ to happen outside of these conditions
     * so for most cases this should be _super good enough_ */
    constexpr inline bool hasZugzwangProneMaterial() const
    {
        if (player == PlayerWhite)
            return occupation(PlayerWhite) == (pieces(WhitePawn) | pieces(WhiteKing));
        else
            return occupation(PlayerBlack) == (pieces(BlackPawn) | pieces(BlackKing));
    }

    inline bool hasInsufficientMaterial() const
    {
        /* cheapest check first - always sufficient material if more than 4 pieces */
        const int totalPieces = std::popcount(occupation(Both));
        if (totalPieces > 4) {
            return false;
        }

        /* if pawns or majors are on the board, there is always sufficient material */
        const uint64_t majorsOrPawns = pieces(Pawn) | pieces(Rook) | pieces(Queen);
        if (std::popcount(majorsOrPawns) != 0) {
            return false;
        }

        if (totalPieces <= 2) {
            /* only kings on the board */
            return true;
        }

        if (totalPieces == 3) {
            const uint64_t minors = pieces(Bishop) | pieces(Knight);

            /* one minor piece + kings is still a draw */
            return std::popcount(minors) == 1;
        }

        if (totalPieces == 4) {
            const uint64_t bishops = pieces(Bishop);

            /* check for exactly one bishop per side */
            const bool oneWhiteBishop = std::popcount(pieces(WhiteBishop)) == 1;

            /* check if bishops are on opposite color squares */
            const bool bishopOnLight = std::popcount(s_lightSquares & bishops) == 1;
            const bool bishopOnDark = std::popcount(s_darkSquares & bishops) == 1;

            return oneWhiteBishop && bishopOnLight && bishopOnDark;
        }

        /* all other cases have potential for sufficient material */
        return false;
    }

    std::array<uint64_t, magic_enum::enum_count<Player>()> attacks {};

    // castling
    uint64_t castlingRights {};

    // which player to perform next move
    Player player;

    std::optional<BoardPosition> enPessant;

    // amount of rounds that the game has been played
    uint16_t fullMoves {};
    uint16_t halfMoves {};

    /* hashes for the current position */
    uint64_t hash {};
    uint64_t kpHash {};
    uint64_t materialHash {};

private:
    static constexpr uint8_t s_pieceTypes = magic_enum::enum_count<ColorlessPiece>();
    static constexpr uint8_t s_bothOffset = magic_enum::enum_count<Piece>();
    static constexpr uint8_t s_occupationOffset = s_bothOffset + s_pieceTypes;

    /* one flat array, so every lookup is a single load:
     * [0, 12)  one board per coloured piece, indexed by Piece (WhitePawn ... BlackKing)
     * [12, 18) both colours per piece type, indexed by ColorlessPiece (Pawn ... King)
     * [18, 21) occupation: white, black, both */
    std::array<uint64_t, s_occupationOffset + magic_enum::enum_count<Occupation>()> m_boards {};
};
