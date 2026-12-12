#pragma once

#include "evaluation/terms.h"
#include "mtune/trace.h"

namespace evaluation {

/* one int16_t table per term, counting how often the term is applied (+1 white, -1 black)
 * NOTE: the tracer only exists in tuning builds (MTUNE_TRACING) - in normal builds MTUNE_TRACE
 * expands to nothing, so the evaluation has no trace code at all */
MTUNE_DECLARE_TRACE(TermTracer, TERM_LIST)

/* names and sizes of all terms - the layout the tuner works with */
constexpr auto s_termInfos = MTUNE_TERM_INFOS(TERM_LIST);
constexpr size_t s_termCount = mtune::countParameters(s_termInfos);

static_assert(sizeof(Terms) == s_termCount * sizeof(TermScore), "terms and traces must have the same layout");

MTUNE_TRACE(static inline TermTracer s_trace {};)

}
