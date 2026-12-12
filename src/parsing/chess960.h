#pragma once

#include <array>
#include <cassert>
#include <cstdint>
#include <string>

namespace parsing {

constexpr static inline uint16_t s_chess960Positions { 960 };
constexpr static inline uint16_t s_chess960StandardIndex { 518 };

/*
 * Back rank of a Chess960 start position (Scharnagl numbering, 0-959) as white pieces, eg. 518 -> "RNBQKBNR"
 * https://www.chessprogramming.org/Reinhard_Scharnagl#Chess960Numbering
 */
constexpr std::array<char, 8> chess960BackRank(uint16_t index)
{
    assert(index < s_chess960Positions);

    std::array<char, 8> rank {};

    /* place a piece on the n'th empty square */
    const auto placeOnEmpty = [&rank](uint8_t n, char piece) {
        for (auto& square : rank) {
            if (square == 0 && n-- == 0) {
                square = piece;
                return;
            }
        }
    };

    rank[(index % 4) * 2 + 1] = 'B'; /* light squared bishop: b, d, f or h */
    index /= 4;
    rank[(index % 4) * 2] = 'B'; /* dark squared bishop: a, c, e or g */
    index /= 4;
    placeOnEmpty(index % 6, 'Q');
    index /= 6;

    constexpr std::array<std::array<uint8_t, 2>, 10> knights { { { 0, 1 }, { 0, 2 }, { 0, 3 }, { 0, 4 }, { 1, 2 }, { 1, 3 }, { 1, 4 }, { 2, 3 }, { 2, 4 }, { 3, 4 } } };

    /* place the second knight first, so the first one doesn't shift the empty squares */
    placeOnEmpty(knights[index][1], 'N');
    placeOnEmpty(knights[index][0], 'N');

    /* remaining squares are always rook, king, rook */
    placeOnEmpty(0, 'R');
    placeOnEmpty(0, 'K');
    placeOnEmpty(0, 'R');

    return rank;
}

/*
 * FEN of a Chess960 start position - black can use another setup than white (double Chess960)
 * Castling is written as X-FEN (KQkq), so index 518 gives the standard start position
 */
inline std::string chess960StartFen(uint16_t whiteIndex, uint16_t blackIndex)
{
    const auto white = chess960BackRank(whiteIndex);
    const auto black = chess960BackRank(blackIndex);

    std::string fen;
    for (const char c : black) {
        fen += static_cast<char>(c - 'A' + 'a');
    }

    fen += "/pppppppp/8/8/8/8/PPPPPPPP/";
    fen.append(white.begin(), white.end());
    fen += " w KQkq - 0 1";

    return fen;
}

inline std::string chess960StartFen(uint16_t index)
{
    return chess960StartFen(index, index);
}

}
