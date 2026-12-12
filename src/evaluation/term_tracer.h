#pragma once

#include "evaluation/terms.h"
#include "meltune/trace.h"

namespace evaluation {

/* one int16_t table per term, counting how often the term is applied (+1 white, -1 black)
 * NOTE: the tracer only exists in tuning builds (MELTUNE_TRACING) - in normal builds MELTUNE_TRACE
 * expands to nothing, so the evaluation has no trace code at all */
MELTUNE_DECLARE_TRACE(TermTracer, TERM_LIST)

/* names and sizes of all terms - the layout the tuner works with */
constexpr auto s_termInfos = MELTUNE_TERM_INFOS(TERM_LIST);
constexpr size_t s_termCount = meltune::countParameters(s_termInfos);

static_assert(sizeof(Terms) == s_termCount * sizeof(TermScore), "terms and traces must have the same layout");

MELTUNE_TRACE(static inline TermTracer s_trace {};)

}
