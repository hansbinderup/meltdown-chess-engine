/*
 * meltdown tuner - meltdown's evaluation traced into meltune
 *
 *   meltdown-tuner [book|data.mlt] [options]   trace the book, tune and write tuned_terms.h
 *   meltdown-tuner export [book] <out.mlt>     only trace the book - tune the file with 'meltune tune'
 *   meltdown-tuner info [book|data.mlt]        data set summary, trace check and fitted K
 */

#include "tuner/engine_tuner.h"

#include "meltune/engine.h"

int main(int argc, char** argv)
{
    return meltune::runTuner(tuner::engineTuner(), argc, argv);
}
