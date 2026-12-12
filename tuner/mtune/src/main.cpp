/*
 * mtune - standalone tuner for traced evaluations
 *
 *   mtune info <data.mtd>              data set summary, trace check and fitted K
 *   mtune tune <data.mtd> [options]    tune and write the results as json
 */

#include "mtune/mtune.h"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <string>
#include <vector>

namespace {

void printUsage()
{
    std::printf("usage:\n"
                "  mtune info <data.mtd> [--positions N]\n"
                "  mtune tune <data.mtd> [options]\n\n%s",
        mtune::s_optionsHelp.data());
}

int info(const std::string& path, const mtune::Options& options)
{
    const auto data = mtune::Dataset::load(path, options.maxPositions);
    const auto check = mtune::checkTraces(data);
    const auto coverage = mtune::computeCoverage(data);

    size_t wins = 0, draws = 0, losses = 0, scored = 0;
    for (size_t i = 0; i < data.size(); i++) {
        wins += data.result[i] > 0.75f;
        draws += data.result[i] > 0.25f && data.result[i] < 0.75f;
        losses += data.result[i] < 0.25f;
        scored += !std::isnan(data.score[i]);
    }

    size_t unused = 0;
    for (const auto c : coverage) {
        unused += c == 0;
    }

    const double n = static_cast<double>(std::max<size_t>(data.size(), 1));
    std::printf("positions:     %zu (%zu with a score)\n", data.size(), scored);
    std::printf("results:       %.1f%% white wins | %.1f%% draws | %.1f%% black wins\n", 100.0 * wins / n, 100.0 * draws / n, 100.0 * losses / n);
    std::printf("parameters:    %zu in %zu tables (%zu never used)\n", data.parameters(), data.layout.tables.size(), unused);
    std::printf("coefficients:  %.1f per position\n", static_cast<double>(data.coefficients.size()) / n);
    std::printf("trace check:   avg deviation %.3f | max %.3f (position %zu)\n", check.averageDeviation, check.maxDeviation, check.worstPosition);

    for (const auto loss : { mtune::Loss::Mse, mtune::Loss::Bce }) {
        const double K = mtune::fitK(data, loss);
        const auto targets = mtune::computeTargets(data, K, 1.0);
        std::printf("fitted K (%s): %.4f (loss %.8f)\n", mtune::toString(loss).data(), K, mtune::staticEvalLoss(data, targets, K, loss));
    }

    std::printf("\n%-28s %6s %14s %10s\n", "table", "size", "avg used", "unused");
    for (const auto& table : data.layout.tables) {
        double used = 0.0;
        size_t never = 0;
        for (uint32_t k = 0; k < table.size; k++) {
            used += static_cast<double>(coverage[table.offset + k]);
            never += coverage[table.offset + k] == 0;
        }
        std::printf("%-28s %6u %14.0f %10zu\n", table.name.c_str(), table.size, used / table.size, never);
    }

    return 0;
}

int tune(const std::string& path, const mtune::Options& options)
{
    std::printf("loading %s..\n", path.c_str());
    auto data = mtune::Dataset::load(path, options.maxPositions);
    const auto layout = data.layout;

    mtune::Dashboard dashboard({ .title = "mtune", .plain = options.plain });
    std::vector<mtune::Observer*> observers { &dashboard };

    std::optional<mtune::JsonlLogger> logger;
    if (!options.logOutput.empty()) {
        observers.push_back(&logger.emplace(options.logOutput));
    }

    /* write the results at every checkpoint, so an interrupted run still leaves something useful */
    const std::string jsonPath = options.jsonOutput.empty() ? std::string("mtune-results.json") : options.jsonOutput;
    struct JsonWriter : mtune::Observer {
        const mtune::Layout& layout;
        std::string path;
        JsonWriter(const mtune::Layout& l, std::string p)
            : layout(l)
            , path(std::move(p))
        {
        }
        void onCheckpoint(const mtune::Result& r) override { mtune::writeJson(path, layout, r); }
    } jsonWriter(layout, jsonPath);
    observers.push_back(&jsonWriter);

    mtune::Observers all(observers);
    mtune::Tuner tuner(std::move(data), options.config);
    const auto result = tuner.run(all);

    mtune::writeReport(stdout, layout, result);
    std::printf("\nresults written to %s\n", jsonPath.c_str());
    return 0;
}

}

int main(int argc, char** argv)
{
    std::vector<std::string> args(argv + 1, argv + argc);

    try {
        if (std::ranges::any_of(args, [](const auto& a) { return a == "help" || a == "--help" || a == "-h"; })) {
            printUsage();
            return 0;
        }

        mtune::Options options;
        const auto rest = mtune::parseOptions(args, options);

        for (const auto& arg : rest) {
            if (arg.starts_with("--")) {
                std::fprintf(stderr, "error: unknown option %s\n", arg.c_str());
                return 1;
            }
        }

        if (rest.size() == 2 && rest[0] == "info") {
            return info(rest[1], options);
        }

        if (rest.size() == 2 && rest[0] == "tune") {
            return tune(rest[1], options);
        }

        printUsage();
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
