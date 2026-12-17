/*
 * Generates the rook and bishop magic numbers used in src/magics/hashing.h
 *
 * Build and run (from the repository root):
 *   magics/scripts/build.sh && ./.build-magics/magics/magics
 *
 * magics/scripts/verify.sh checks that hashing.h matches the output (runs in CI)
 *
 * The output is deterministic (fixed seed) and can be pasted directly into hashing.h
 */

#include "magics/hashing.h"
#include "movegen/bishops.h"
#include "movegen/rooks.h"

#include <array>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <fmt/format.h>
#include <vector>

namespace {

/* xorshift64* - seeded with "Meltdown" in ASCII */
class Prng {
public:
    uint64_t next()
    {
        m_state ^= m_state >> 12;
        m_state ^= m_state << 25;
        m_state ^= m_state >> 27;
        return m_state * 0x2545f4914f6cdd1dULL;
    }

    /* magics with few set bits are much more likely to work */
    uint64_t sparse()
    {
        return next() & next() & next();
    }

private:
    uint64_t m_state = 0x4d656c74646f776eULL;
};

using AttackFunc = uint64_t (*)(int square, uint64_t occupancy);

uint64_t findMagic(Prng& prng, uint64_t mask, int square, AttackFunc attacksFunc)
{
    const int bits = std::popcount(mask);
    const size_t size = 1ULL << bits;

    /* enumerate every occupancy subset of the mask (carry-rippler) and its attacks */
    std::vector<uint64_t> occupancies;
    std::vector<uint64_t> attacks;
    uint64_t subset = 0;
    do {
        occupancies.push_back(subset);
        attacks.push_back(attacksFunc(square, subset));
        subset = (subset - mask) & mask;
    } while (subset);

    /* 'epoch' marks which slots were written in the current attempt so the table never needs clearing */
    std::vector<uint64_t> table(size);
    std::vector<uint32_t> epoch(size, 0);

    for (uint32_t attempt = 1; attempt < 100'000'000; ++attempt) {
        const uint64_t magic = prng.sparse();

        /* quick reject: the top byte of the product must be well populated */
        if (std::popcount((mask * magic) & 0xff00000000000000ULL) < 6)
            continue;

        bool ok = true;
        for (size_t i = 0; i < occupancies.size() && ok; ++i) {
            const size_t index = (occupancies[i] * magic) >> (64 - bits);

            if (epoch[index] != attempt) {
                epoch[index] = attempt;
                table[index] = attacks[i];
            } else if (table[index] != attacks[i]) {
                /* collisions are only allowed if they map to the same attacks */
                ok = false;
            }
        }

        if (ok)
            return magic;
    }

    fmt::print(stderr, "failed to find magic for square {}\n", square);
    std::exit(EXIT_FAILURE);
}

void printMagics(std::string_view name, const std::array<uint64_t, 64>& magics)
{
    fmt::print("// {}\nconstexpr auto s_magic = std::to_array<uint64_t>({{\n", name);
    for (const auto magic : magics) {
        fmt::print("    0x{:x}ULL,\n", magic);
    }
    fmt::print("}});\n\n");
}

}

int main()
{
    Prng prng;
    std::array<uint64_t, 64> rookMagics {};
    std::array<uint64_t, 64> bishopMagics {};

    for (int square = 0; square < 64; ++square) {
        const uint64_t rookMask = movegen::s_rookMasksTable[square];
        const uint64_t bishopMask = movegen::s_bishopMasksTable[square];

        /* the masks and the shifts in hashing.h must agree */
        if (std::popcount(rookMask) != magic::hashing::rooks::s_relevantBits[square]
            || std::popcount(bishopMask) != magic::hashing::bishops::s_relevantBits[square]) {
            fmt::print(stderr, "relevant bits mismatch for square {}\n", square);
            return EXIT_FAILURE;
        }

        rookMagics[square] = findMagic(prng, rookMask, square, movegen::rookAttacksWithBlock);
        bishopMagics[square] = findMagic(prng, bishopMask, square, movegen::bishopAttacksWithBlock);
    }

    printMagics("rooks", rookMagics);
    printMagics("bishops", bishopMagics);

    return EXIT_SUCCESS;
}
