/* mtune self test: tunes a synthetic linear evaluation and checks that the hidden values are recovered */

#include "mtune/mtune.h"

#include <cstdio>
#include <filesystem>
#include <random>

#define SELFTEST_TERMS(X) \
    X(material, 4)        \
    X(bonus, 8)

MTUNE_DECLARE_TRACE(SelftestTrace, SELFTEST_TERMS)

namespace {

int failures = 0;

void check(bool condition, const char* what)
{
    std::printf("%s %s\n", condition ? "[ok]  " : "[FAIL]", what);
    failures += !condition;
}

}

int main()
{
    constexpr auto infos = MTUNE_TERM_INFOS(SELFTEST_TERMS);
    auto layout = mtune::Layout::fromInfos(infos);
    const size_t P = layout.parameters();
    check(P == 12, "layout has 12 parameters");
    check(layout.parameterName(5) == "bonus[1]", "parameter names");

    /* hidden "engine" values */
    std::vector<double> hidden(2 * P);
    std::mt19937_64 rng { 42 };
    std::uniform_real_distribution<double> value(-150.0, 150.0);
    for (auto& v : hidden) {
        v = value(rng);
    }
    layout.current = hidden;

    mtune::Dataset data(layout);
    std::uniform_int_distribution<int> count(-2, 2);
    std::uniform_real_distribution<double> unit(0.0, 1.0);

    for (int n = 0; n < 200000; n++) {
        SelftestTrace trace {};
        for (auto& t : trace.material) {
            t = static_cast<int16_t>(count(rng));
        }
        for (auto& t : trace.bonus) {
            t = static_cast<int16_t>(count(rng) * (unit(rng) < 0.3));
        }

        const auto flat = mtune::flatTrace(trace);
        const double phase = unit(rng);
        double mg = 0.0, eg = 0.0;
        for (size_t i = 0; i < P; i++) {
            mg += flat[i] * hidden[i];
            eg += flat[i] * hidden[P + i];
        }

        const double E = phase * mg + (1.0 - phase) * eg;
        const float result = unit(rng) < mtune::sigmoid(1.0, E) ? 1.0f : 0.0f;
        data.add({ .result = result, .mgFactor = static_cast<float>(phase), .egFactor = static_cast<float>(1.0 - phase), .staticEval = static_cast<float>(E) }, flat);
    }

    /* file round trip */
    const auto path = (std::filesystem::temp_directory_path() / "mtune-selftest.mtd").string();
    data.save(path);
    auto loaded = mtune::Dataset::load(path);
    std::filesystem::remove(path);
    check(loaded.size() == data.size() && loaded.coefficients.size() == data.coefficients.size(), "file round trip");
    check(loaded.layout.tables[1].name == "bonus" && loaded.layout.current == hidden, "file round trip keeps the layout");

    const auto traceCheck = mtune::checkTraces(loaded);
    check(traceCheck.maxDeviation < 0.01, "linear evaluation reproduces the static evaluation");

    const double K = mtune::fitK(loaded, mtune::Loss::Bce);
    std::printf("       fitted K: %.3f\n", K);
    check(std::abs(K - 1.0) < 0.1, "K fit finds the K the data was generated with");

    struct Variant {
        const char* name;
        mtune::OptimizerType type;
        bool biasCorrection;
    };

    for (const auto& variant : { Variant { "adam", mtune::OptimizerType::Adam, false },
             Variant { "adam (bias corrected)", mtune::OptimizerType::Adam, true },
             Variant { "nadam (bias corrected)", mtune::OptimizerType::NAdam, true } }) {
        mtune::Config config;
        config.epochs = 20;
        config.batchSize = 4096;
        config.K = 1.0;
        config.loss = mtune::Loss::Bce;
        config.optimizer.type = variant.type;
        config.optimizer.biasCorrection = variant.biasCorrection;
        config.schedule = { .type = mtune::ScheduleType::Cosine, .learningRate = 2.0 };
        config.checkpointInterval = 0;

        mtune::Observer silent;
        mtune::Tuner tuner(loaded, config);
        const auto result = tuner.run(silent);

        double maxError = 0.0;
        size_t withinErrorBars = 0;
        for (size_t i = 0; i < 2 * P; i++) {
            const double error = std::abs(result.params[i] - hidden[i]);
            maxError = std::max(maxError, error);
            withinErrorBars += error < 3.0 * result.statistics.standardError[i];
        }

        std::printf("       %s: max error %.2f, %zu/%zu within 3 se, val loss %.6f\n",
            variant.name, maxError, withinErrorBars, 2 * P, result.validationLoss);
        check(maxError < 15.0, "tuning recovers the hidden values");
        check(withinErrorBars >= 2 * P - 2, "standard errors are realistic");
    }

    return failures == 0 ? 0 : 1;
}
