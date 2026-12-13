/*
 * meltdown tuner - meltdown's evaluation traced into meltune
 *
 *   meltdown-tuner [book|data.mlt] [options]   trace the book, tune and write tuned_terms.h
 *   meltdown-tuner export [book] <out.mlt>     only trace the book - tune the file with 'meltune tune'
 *   meltdown-tuner info [book|data.mlt]        data set summary, trace check and fitted K
 */

#include "tuner/traces.h"

#include "meltune/engine.h"

int main(int argc, char** argv)
{
    const meltune::EngineTuner tuner {
        .name = "meltdown-tuner",
        .title = "MELTDOWN TUNER",
        .defaultBook = TRAINING_DATA_PATH,
        .layout = tuner::createLayout,
        .trace = tuner::tracePosition,
        .output = GENERATED_FILE,
        .header = tuner::tunedTermsFormat(),
        /* K is fixed as search margins etc. depend on the scale of the evaluation */
        .defaults = [](meltune::Options& options) { options.config.K = 3.0; },
        .notes = "K defaults to 3.0 for meltdown (use --k to change it)\n"
                 "download the default book with tuner/scripts/download-training-data.sh",
    };

    return meltune::runTuner(tuner, argc, argv);
}
