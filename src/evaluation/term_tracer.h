#pragma once

#include "evaluation/terms.h"
#include "meltune/trace.h"

#include <array>

namespace evaluation {

/* one int16_t table per term, counting how often the term is applied (+1 white, -1 black)
 * NOTE: the tracer only exists in tuning builds (MELTUNE_TRACING) - in normal builds MELTUNE_TRACE
 * expands to nothing, so the evaluation has no trace code at all */
MELTUNE_DECLARE_TRACE(TermTracer, TERM_LIST)

/* names and sizes of all terms - the layout the tuner works with */
constexpr auto s_termInfos = MELTUNE_TERM_INFOS(TERM_LIST);
constexpr size_t s_termCount = meltune::countParameters(s_termInfos);

static_assert(sizeof(Terms) == s_termCount * sizeof(TermScore), "terms and traces must have the same layout");

/* thread_local: the tuner traces books on all cores, every thread with its own trace */
MELTUNE_TRACE(inline thread_local TermTracer s_trace {};)

/* king safety is applied non-linearly, so its inputs are traced for each king separately
 * each trace is from the perspective of the player whose king is in danger */
MELTUNE_TRACE(inline thread_local std::array<TermTracer, 2> s_safetyTrace {};)

/* complexity depends on the full eg score, so it is traced separately */
MELTUNE_TRACE(inline thread_local TermTracer s_complexityTrace {};)

}
