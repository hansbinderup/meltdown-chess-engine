#pragma once

#include "evaluation/score.h"
#include <cstdint>

/* Tunable Parameters for SPSA Optimization
 *
 * This list defines all engine parameters that can be tuned using SPSA.
 *
 * Each parameter includes the following fields:
 *   - Name:  The identifier used by the engine, UCI interface, and SPSA tuner.
 *   - Type:  The data type where the parameter is stored.
 *   - Value: The current or tuned value used by the engine.
 *   - Min:   The minimum value allowed during tuning.
 *   - Max:   The maximum value allowed during tuning.
 *   - Step:  The step size used by SPSA for parameter perturbation.
 *
 * These definitions are used to:
 *   - Generate UCI options for tuner to interface with
 *   - Provide input to the SPSA tuning algorithm
 *   - Create either immutable or mutable engine parameters
 *
 * For more details, see: src/spsa/README.md */
#define TUNABLE_LIST(TUNABLE)                                       \
    TUNABLE(rfpMargin, Score, 57, 25, 150, 5)                       \
    TUNABLE(rfpWorseningMargin, Score, 7, 0, 75, 5)                 \
    TUNABLE(nmpReductionBase, uint8_t, 5, 1, 6, 1)                  \
    TUNABLE(nmpReductionDivisor, uint8_t, 4, 2, 8, 1)               \
    TUNABLE(nmpEvalDivisor, Score, 208, 100, 400, 20)               \
    TUNABLE(razorMargin, Score, 227, 100, 400, 20)                  \
    TUNABLE(lmpBase, uint8_t, 3, 1, 8, 1)                           \
    TUNABLE(fpBase, Score, 27, 0, 200, 10)                          \
    TUNABLE(fpMargin, Score, 71, 20, 200, 10)                       \
    TUNABLE(seeQuietMargin, Score, 53, 20, 120, 5)                  \
    TUNABLE(seeNoisyMargin, Score, 21, 5, 50, 2)                    \
    TUNABLE(seMargin, Score, 31, 4, 64, 4)                          \
    TUNABLE(seDoubleMargin, Score, 9, 0, 60, 3)                     \
    TUNABLE(seTripleMargin, Score, 150, 40, 250, 10)                \
    TUNABLE(aspirationWindow, Score, 17, 10, 60, 3)                 \
    TUNABLE(aspirationMaxWindow, uint16_t, 774, 200, 1000, 50)      \
    TUNABLE(pawnCorrectionWeight, uint16_t, 451, 100, 500, 25)      \
    TUNABLE(materialCorrectionWeight, uint16_t, 583, 500, 1500, 50) \
    TUNABLE(threatCorrectionWeight, uint16_t, 617, 250, 1000, 25)   \
    TUNABLE(nonPawnCorrectionWeight, uint16_t, 335, 100, 1000, 25)  \
    TUNABLE(timeManIncFrac, uint16_t, 122, 1, 150, 5)               \
    TUNABLE(timeManBaseFrac, uint16_t, 42, 1, 150, 5)               \
    TUNABLE(timeManLimitFrac, uint16_t, 80, 1, 150, 5)              \
    TUNABLE(timeManSoftFrac, uint16_t, 62, 1, 150, 5)               \
    TUNABLE(timeManHardFrac, uint16_t, 456, 100, 500, 20)           \
    TUNABLE(timeManNodeFracBase, uint8_t, 140, 1, 200, 10)          \
    TUNABLE(timeManNodeFracMultiplier, uint8_t, 180, 1, 200, 10)    \
    TUNABLE(timeManTrendPrevWeight, uint16_t, 60, 0, 200, 10)       \
    TUNABLE(timeManTrendIterWeight, uint16_t, 40, 0, 200, 10)       \
    TUNABLE(timeManInstabilityMul, uint16_t, 100, 0, 300, 15)       \
    TUNABLE(timeManPlyBase, uint16_t, 39, 0, 100, 5)                \
    TUNABLE(timeManPlyMul, uint16_t, 93, 0, 200, 10)                \
    TUNABLE(timeManLogTimeMul, uint16_t, 10, 0, 40, 3)              \
    TUNABLE(timeManBehindMul, uint16_t, 90, 0, 150, 10)             \
    TUNABLE(seePawnValue, int32_t, 94, 50, 200, 5)                  \
    TUNABLE(seeKnightValue, int32_t, 247, 200, 500, 10)             \
    TUNABLE(seeBishopValue, int32_t, 339, 200, 500, 10)             \
    TUNABLE(seeRookValue, int32_t, 557, 350, 750, 10)               \
    TUNABLE(seeQueenValue, int32_t, 846, 750, 1150, 10)             \
    TUNABLE(historyBonusMargin, int32_t, 235, 50, 400, 20)          \
    TUNABLE(historyBonusBase, int32_t, 4, 0, 300, 20)               \
    TUNABLE(historyBonusMax, int32_t, 1831, 500, 3000, 100)         \
    TUNABLE(historyLmrDivisor, int32_t, 8118, 2048, 16384, 512)     \
    TUNABLE(captHistOrderDivisor, int32_t, 62, 16, 256, 8)          \
    TUNABLE(captHistLmrDivisor, int32_t, 6144, 2048, 16384, 512)

/* fixed search limits - depth cutoffs are design choices and are not tuned,
 * as SPSA struggles with small integer ranges */
namespace spsa {
constexpr inline uint8_t rfpDepthLimit = 8;
constexpr inline uint8_t nmpDepthLimit = 3; /* minimum depth */
constexpr inline uint8_t razorDepthLimit = 3;
constexpr inline uint8_t iirDepthLimit = 4; /* minimum depth */
constexpr inline uint8_t lmpDepthLimit = 8;
constexpr inline uint8_t fpDepthLimit = 8;
constexpr inline uint8_t seeDepthLimit = 8;
constexpr inline uint8_t lmrDepthLimit = 3; /* minimum depth */
constexpr inline uint8_t lmrMinMoves = 2; /* moves searched before reducing */
constexpr inline uint8_t seDepthLimit = 8; /* minimum depth */
constexpr inline uint8_t seTtDepthMargin = 3;
constexpr inline uint8_t seDoubleExtensionsLimit = 6; /* per line */
constexpr inline uint8_t aspirationMinDepth = 4;
}

#ifdef SPSA

#include "interface/uci_options.h"
#include <array>

#define TUNABLE_CONSTEXPR(type) static inline type

/* params should be mutable when tuning */
#define MUTABLE_TUNABLE(name, type, value, min, max, step) TUNABLE_CONSTEXPR(type) name = value;

namespace spsa {
TUNABLE_LIST(MUTABLE_TUNABLE)

#define STRINGIFY(x) #x
#define UCI_SPSA_OPTION(name, type, value, min, max, step) \
    ucioption::make<ucioption::spin>(STRINGIFY(name), value, ucioption::Limits { min, max }, [](uint64_t val) { spsa::name = val; }),

static inline auto uciOptions = std::to_array<ucioption::UciOption>({ TUNABLE_LIST(UCI_SPSA_OPTION) });

#define SPSA_INPUT(name, type, value, min, max, step) \
    #name ", int, " #value ".0, " #min ".0, " #max ".0, " #step ".0, 0.002\n"

static inline std::string_view inputsPrint = TUNABLE_LIST(SPSA_INPUT);

}

#else

#define TUNABLE_CONSTEXPR(type) constexpr static inline type

/* params should be immutable when not tuning */
#define IMMUTABLE_TUNABLE(name, type, value, min, max, step) TUNABLE_CONSTEXPR(type) name = value;

namespace spsa {
TUNABLE_LIST(IMMUTABLE_TUNABLE)
}

#endif
