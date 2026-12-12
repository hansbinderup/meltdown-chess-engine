#include "fmt/base.h"
#include "fmt/format.h"
#include "tuner/gradient_descent.h"

int main()
{
    fmt::println("\n##########################\n"
                 "      MELTDOWN TUNER      \n"
                 "##########################\n\n"
                 "Threads: {}\n"
                 "Positions: {}\n"
                 "Terms: {}\n"
                 "Epochs: {}\n"
                 "Batch size: {}\n"
                 "Learning rate: {:.2f} (x{:.2f} every {} epochs)\n\n",
        tuner::s_threads, tuner::s_positions, tuner::s_nTerms, tuner::s_epochs,
        tuner::s_batchSize == 0 ? std::string("full batch") : std::to_string(tuner::s_batchSize),
        tuner::s_learningRate, tuner::s_lrStepRate, tuner::s_lrDropRate);

    tuner::runGradientDescentTuning();

    return 0;
}
