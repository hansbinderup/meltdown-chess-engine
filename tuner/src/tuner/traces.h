#pragma once

/* meltdown's side of meltune: the terms with their current values and how one position is traced */

#include "core/bit_board.h"
#include "evaluation/static_evaluation.h"
#include "evaluation/term_tracer.h"
#include "parsing/fen_parser.h"

#include "meltune/engine.h"

#include <algorithm>
#include <array>
#include <utility>

namespace tuner {

/* index of the king safety group in the layout (the first group) */
constexpr uint16_t s_kingSafetyGroup { 0 };

/* the terms of the evaluation with the values the engine currently uses (tuned_terms.h) */
inline meltune::Layout createLayout()
{
    auto layout = meltune::Layout::fromInfos(evaluation::s_termInfos);

    /* king safety: the danger of each king is summed from the safety terms and applied non-linearly
     * mirrors getKingSafetyScore: mg -clamp(danger, 0, max)^2 / 720, eg -max(danger, 0) / 20 */
    layout.addGroup({
        .name = "kingSafety",
        .mg = { .scale = -1.0, .power = 2, .divisor = 720.0, .low = 0.0, .high = static_cast<double>(evaluation::s_maxKingDanger) },
        .eg = { .scale = -1.0, .power = 1, .divisor = 20.0, .low = 0.0 },
    });

    const auto* terms = reinterpret_cast<const evaluation::TermScore*>(&evaluation::s_terms);
    for (size_t i = 0; i < evaluation::s_termCount; i++) {
        layout.setCurrent(i, terms[i].mg(), terms[i].eg());
    }

    /* complexity: eg += sign(eg) * max(complexity, -|eg|) - mirrors applyComplexity (eg only, no upper limit) */
    layout.complexity.eg = { .enabled = true };

    return layout;
}

/* everything the static evaluation multiplies the mg and eg scores with: game phase, eg scale factor
 * and fifty move scaling - this way the linear evaluation mirrors the static evaluation exactly */
inline std::pair<float, float> computeFactors(const BitBoard& board, uint8_t scaleFactor)
{
    const double phase = evaluation::computeGamePhase(board);
    const double mgFactor = phase / s_middleGamePhase;
    const double egFactor = (s_middleGamePhase - phase) / s_middleGamePhase * scaleFactor / static_cast<double>(evaluation::ScaleFactor::Normal);
    const double fiftyMoveFactor = (200.0 - std::min<int>(board.halfMoves, 100)) / 200.0;

    return { static_cast<float>(mgFactor * fiftyMoveFactor), static_cast<float>(egFactor * fiftyMoveFactor) };
}

/* traces one position - meltune calls this from all threads, so the evaluation and the trace are per thread */
inline bool tracePosition(const meltune::BookLine& line, meltune::PositionSink& sink)
{
    thread_local evaluation::StaticEvaluation staticEval {};

    const auto board = parsing::FenParser::parse(line.fen);
    if (!board.has_value()) {
        return false;
    }

    /* trace should always be reset between each evaluation */
    evaluation::s_trace = {};
    evaluation::s_safetyTrace = {};
    evaluation::s_complexityTrace = {};
    const Score score = staticEval.get(*board);

    /* NOTE: the scale factor is computed with the current terms as the strong side depends on the eval */
    const auto [mgFactor, egFactor] = computeFactors(*board, staticEval.getLastScaleFactor());

    /* one king safety instance per king - the trace is from the perspective of the king in danger */
    const std::array<meltune::GroupTrace, 2> safety {
        meltune::GroupTrace { .group = s_kingSafetyGroup, .sign = 1, .trace = meltune::flatTrace(evaluation::s_safetyTrace[PlayerWhite]) },
        meltune::GroupTrace { .group = s_kingSafetyGroup, .sign = -1, .trace = meltune::flatTrace(evaluation::s_safetyTrace[PlayerBlack]) },
    };

    sink.add({ .mgFactor = mgFactor,
                 .egFactor = egFactor,
                 .staticEval = static_cast<float>(board->player == PlayerWhite ? score : -score) },
        meltune::flatTrace(evaluation::s_trace), safety, meltune::flatTrace(evaluation::s_complexityTrace));

    return true;
}

/* tuned_terms.h - one entry per line, as clang-format leaves it */
inline meltune::HeaderFormat tunedTermsFormat()
{
    return {
        .prologue = R"(#pragma once

/* ===========================================================
   Auto-Generated Tuning Parameters
   -----------------------------------------------------------
   Generated: {date} at {time}
   -----------------------------------------------------------
   Parameters:
     ▸ K-value          = {k}
     ▸ Learning Rate    = {lr}
     ▸ Epochs           = {epoch}
     ▸ Positions        = {positions}
     ▸ Error            = {train_loss}
     ▸ Validation error = {validation_loss}
   -----------------------------------------------------------
   See the 'tuner/' for more information on how to generate
   =========================================================== */

#include "evaluation/terms.h"

namespace evaluation {{

constexpr Terms s_terms = {{
)",
        .tableBegin = "    .{name} = {{\n",
        .entry = "        TermScore({mg}, {eg}),\n",
        .tableEnd = "    }},\n",
        .epilogue = "}};\n}}\n",
    };
}

}
