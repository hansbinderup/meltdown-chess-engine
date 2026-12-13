#pragma once

/* meltdown's side of meltune: the terms with their current values and how one position is traced */

#include "core/bit_board.h"
#include "evaluation/static_evaluation.h"
#include "evaluation/term_tracer.h"
#include "parsing/fen_parser.h"

#include "meltune/engine.h"

#include <algorithm>
#include <utility>

namespace tuner {

/* the terms of the evaluation with the values the engine currently uses (tuned_terms.h) */
inline meltune::Layout createLayout()
{
    auto layout = meltune::Layout::fromInfos(evaluation::s_termInfos);

    const auto* terms = reinterpret_cast<const evaluation::TermScore*>(&evaluation::s_terms);
    for (size_t i = 0; i < evaluation::s_termCount; i++) {
        layout.setCurrent(i, terms[i].mg(), terms[i].eg());
    }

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
    const Score score = staticEval.get(*board);

    /* NOTE: the scale factor is computed with the current terms as the strong side depends on the eval */
    const auto [mgFactor, egFactor] = computeFactors(*board, staticEval.getLastScaleFactor());

    sink.add({ .mgFactor = mgFactor,
                 .egFactor = egFactor,
                 .staticEval = static_cast<float>(board->player == PlayerWhite ? score : -score) },
        meltune::flatTrace(evaluation::s_trace));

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
