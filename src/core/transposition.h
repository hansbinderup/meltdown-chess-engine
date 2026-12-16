#pragma once

#include "fmt/base.h"
#include "movegen/move_types.h"
#include "utils/memory.h"
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <cstdint>
#include <limits>

namespace core {

enum TtFlag : uint8_t {
    TtExact = 0,
    TtAlpha = 1,
    TtBeta = 2,
};

/* Storage for smaller (< 8 bits) types stored in TT data
 * 0b00000011 -> flag (2 bits)
 * 0b00000100 ->   pv (1 bit)
 * 0b11111000 ->  age (5 bits) */
struct TtInfo {
    TtInfo() = default;
    TtInfo(TtFlag flag, bool isPv, uint8_t age)
        : data((flag & s_flagMask)
              | (isPv << s_pvShift)
              | ((age << s_ageShift) & s_ageMask))
    {
    }

    /* tt flag - which bound the entry has */
    inline TtFlag flag() const
    {
        return static_cast<TtFlag>(data & s_flagMask);
    }

    /* flag to indicate if this entry is/was following the PV line */
    inline bool pv() const
    {
        return data & s_pvFlag;
    }

    /* search generation the entry was written in */
    inline uint8_t age() const
    {
        return (data & s_ageMask) >> s_ageShift;
    }

    /* number of different ages - the age wraps around after this */
    constexpr static inline uint8_t ageCycle()
    {
        return s_ageCycle;
    }

private:
    uint8_t data;

    static constexpr inline uint8_t s_flagMask { 0b11 };
    static constexpr inline uint8_t s_pvFlag { 0b100 };
    static constexpr inline uint8_t s_pvShift { 2 };
    static constexpr inline uint8_t s_ageMask { 0b11111000 };
    static constexpr inline uint8_t s_ageShift { 3 };
    static constexpr inline uint8_t s_ageCycle { 1 << 5 };
};

struct TtEntryData {
    uint8_t depth;
    TtInfo info;
    Score score;
    Score eval;
    movegen::Move move;
};

static_assert(std::atomic<TtEntryData>::is_always_lock_free);

static_assert(sizeof(TtEntryData) == sizeof(uint64_t));

/* the key is stored xor'ed with the data - if threads write the key and the data
 * of an entry at the same time then the key won't match the data anymore and the
 * entry is ignored instead of returning the data of another position */
struct TtEntry {
    std::atomic<uint64_t> key { 0 };
    std::atomic<TtEntryData> data;

    static inline uint64_t encodeKey(uint64_t key, const TtEntryData& data)
    {
        return key ^ std::bit_cast<uint64_t>(data);
    }
};

/* entries sharing the same index - one bucket fills exactly one cache line
 * so all entries are loaded by a single prefetch */
constexpr inline std::size_t s_ttBucketEntries { 4 };
constexpr inline std::size_t s_cacheLineSize { 64 };

struct alignas(s_cacheLineSize) TtBucket {
    std::array<TtEntry, s_ttBucketEntries> entries;
};

static_assert(sizeof(TtBucket) == s_cacheLineSize);

constexpr inline std::optional<Score> testEntry(const TtEntryData& entryData, uint8_t ply, uint8_t depth, Score alpha, Score beta)
{
    if (entryData.depth < depth || entryData.score == s_noScore)
        return std::nullopt;

    const Score relScore = scoreRelative(entryData.score, ply);
    const auto flag = entryData.info.flag();

    if (flag == TtExact)
        return relScore;
    else if (flag == TtAlpha && relScore <= alpha)
        return relScore;
    else if (flag == TtBeta && relScore >= beta)
        return relScore;

    return std::nullopt;
}

class TranspositionTable {
public:
    /* frees the memory of the current table (if any) and allocates the amount provided in MB
     * NOTE: NOT THREAD SAFE */
    static void setSizeMb(std::size_t sizeMb)
    {
        if (sizeMb <= 0) {
            fmt::println("Invalid size: {}mb", sizeMb);
            return;
        }

        if (s_tableSize > 0) {
            utils::alignedFree(s_table);
        }

        s_tableSize = tableSizeFromMb(sizeMb);
        s_sizeMb = sizeMb;
        s_table = static_cast<TtBucket*>(utils::alignedAllocLarge(alignof(TtBucket), s_tableSize * sizeof(TtBucket)));

        if (s_table == nullptr) {
            fmt::println("Could not allocate memory for hash table");
            s_tableSize = 0;
            s_sizeMb = 0;
        }

        clear();
    }

    /* prefetches the memory and loads it into L1 cache line */
    constexpr static void prefetch([[maybe_unused]] uint64_t key)
    {
        assert(s_tableSize > 0);
        __builtin_prefetch(&s_table[computeHashIndex(key)]);
    }

    static std::size_t getSizeMb()
    {
        return s_sizeMb;
    }

    static void clear()
    {
        for (size_t i = 0; i < s_tableSize; i++) {
            for (auto& entry : s_table[i].entries) {
                entry.key = 0;
                entry.data = TtEntryData();
            }
        }

        s_age.store(0, std::memory_order_relaxed);
    }

    /* start a new search generation - entries from older searches are replaced first
     * NOTE: should only be called while no search is running */
    static void incrementAge()
    {
        const uint8_t age = (s_age.load(std::memory_order_relaxed) + 1) % TtInfo::ageCycle();
        s_age.store(age, std::memory_order_relaxed);
    }

    static uint16_t getHashFull()
    {
        assert(s_tableSize * s_ttBucketEntries >= 1000);

        /* should be returned as permill */
        uint16_t permill = 0;
        const uint8_t age = s_age.load(std::memory_order_relaxed);

        /* table access is pseudo random so the most efficient way of finding
         * the permill occupation must be accessing 1000 random entries and
         * check if they're written to in the current search */
        for (uint16_t i = 0; i < 1000; i++) {
            const auto& entry = s_table[i / s_ttBucketEntries].entries[i % s_ttBucketEntries];
            const uint64_t key = entry.key.load(std::memory_order_relaxed);
            const auto data = entry.data.load(std::memory_order_relaxed);

            if (key != 0 && data.info.age() == age) {
                permill++;
            }
        }

        return permill;
    }

    constexpr static std::optional<TtEntryData> probe(uint64_t key)
    {
        assert(s_tableSize > 0);

        auto& bucket = s_table[computeHashIndex(key)];

        for (auto& entry : bucket.entries) {
            const uint64_t entryKey = entry.key.load(std::memory_order_relaxed);
            const auto entryData = entry.data.load(std::memory_order_relaxed);

            if (entryKey == TtEntry::encodeKey(key, entryData)) {
                return entryData;
            }
        }

        return std::nullopt;
    }

    constexpr static void writeEntry(uint64_t key, Score score, Score eval, movegen::Move move, bool ttPv, uint8_t depth, uint8_t ply, TtFlag flag)
    {
        assert(s_tableSize > 0);

        const uint8_t age = s_age.load(std::memory_order_relaxed);
        auto& bucket = s_table[computeHashIndex(key)];

        /* pick the entry to write:
         *   - the entry with the same key (if any)
         *   - otherwise an empty entry (if any)
         *   - otherwise the least valuable entry: shallow entries from old searches go first */
        TtEntry* replace = &bucket.entries.front();
        int32_t replaceValue = std::numeric_limits<int32_t>::max();
        bool sameKey = false;

        for (auto& entry : bucket.entries) {
            const uint64_t entryKey = entry.key.load(std::memory_order_relaxed);
            const auto entryData = entry.data.load(std::memory_order_relaxed);

            if (entryKey == TtEntry::encodeKey(key, entryData)) {
                replace = &entry;
                sameKey = true;
                break;
            }

            /* empty entries are filled from the front of the bucket */
            if (entryKey == 0) {
                if (replaceValue != std::numeric_limits<int32_t>::min()) {
                    replace = &entry;
                    replaceValue = std::numeric_limits<int32_t>::min();
                }
                continue;
            }

            const int32_t value = entryValue(entryData, age);
            if (value < replaceValue) {
                replace = &entry;
                replaceValue = value;
            }
        }

        const auto entryData = replace->data.load(std::memory_order_relaxed);

        /* only update entry if a better one is found */
        if (!sameKey
            || entryData.move.isNull()
            || entryData.info.age() != age
            || depth + (2 * ttPv) >= entryData.depth
            || (flag == TtExact && entryData.info.flag() != TtExact)) {

            /* don't overwrite move if we have one stored! */
            if (sameKey && move.isNull()) {
                move = entryData.move;
            }

            TtEntryData newData {
                .depth = depth,
                .info = TtInfo(flag, ttPv, age),
                .score = scoreAbsolute(score, ply),
                .eval = eval,
                .move = move,
            };

            // Can be racy
            replace->key.store(TtEntry::encodeKey(key, newData), std::memory_order_relaxed);
            replace->data.store(newData, std::memory_order_relaxed);
        }
    }

    constexpr static std::size_t tableSizeFromMb(size_t sizeMb)
    {
        return (sizeMb * 1024 * 1024) / sizeof(TtBucket);
    }

    /* how valuable an entry is to keep - deep entries from the current search are kept the longest */
    constexpr static int32_t entryValue(const TtEntryData& entryData, uint8_t age)
    {
        const uint8_t ageDistance = (TtInfo::ageCycle() + age - entryData.info.age()) % TtInfo::ageCycle();
        return entryData.depth - s_ageWeight * ageDistance;
    }

    constexpr static inline uint64_t computeHashIndex(uint64_t key)
    {
        /* computes a fast hash index using 128-bit multiplication
         *
         * this avoids costly division (modulo) by using the upper 64 bits of
         * (key * tableSize), a method known as multiply-shift hashing
         *
         * this is faster than key % tableSize, but may introduce slight bias
         * if tableSize is not a power of two */

        using uint128_t = unsigned __int128;
        return static_cast<uint64_t>((static_cast<uint128_t>(key) * static_cast<uint128_t>(s_tableSize)) >> 64);
    }

private:
    static inline std::size_t s_tableSize { 0 };
    static inline std::size_t s_sizeMb { 0 };
    static inline TtBucket* s_table;
    static inline std::atomic<uint8_t> s_age { 0 };

    /* depth an entry is worth per search generation it is old */
    constexpr static inline int32_t s_ageWeight { 8 };
};
}
