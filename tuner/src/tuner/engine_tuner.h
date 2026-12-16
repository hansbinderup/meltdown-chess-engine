#pragma once

/* meltdown's tuner: used by meltdown-tuner and by the engine's tuning build ('meltune tune --engine') */

#include "tuner/traces.h"

#include "meltune/engine.h"

namespace tuner {

inline const meltune::EngineTuner& engineTuner()
{
    static const meltune::EngineTuner s_tuner {
        .name = "meltdown-tuner",
        .title = "MELTDOWN TUNER",
        .defaultBook = TRAINING_DATA_PATH,
        .layout = createLayout,
        .trace = tracePosition,
        .output = GENERATED_FILE,
        .header = tunedTermsFormat(),
        /* K is fixed as search margins etc. depend on the scale of the evaluation */
        .defaultArgs = { "--k", "3" },
        .notes = "K defaults to 3.0 for meltdown (use --k to change it)\n"
                 "download the default book with tuner/scripts/download-training-data.sh",
    };

    return s_tuner;
}

}
