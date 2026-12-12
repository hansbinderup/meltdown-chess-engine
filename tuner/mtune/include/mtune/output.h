#pragma once

/*
 * mtune - writing the results
 *
 *   writeJson:   all tables with tuned values, standard errors, coverage and the engine's current values
 *   writeReport: a human readable per table summary - which tables moved, which are poorly constrained
 *
 * engines write their own source file (eg. a C++ header) from Result::params and Layout::tables -
 * see the meltdown tuner for an example.
 */

#include "mtune/tuner.h"

#include <cstdio>
#include <format>
#include <string>

namespace mtune {

inline void writeJson(const std::string& path, const Layout& layout, const Result& result)
{
    std::FILE* f = std::fopen(path.c_str(), "w");
    if (!f) {
        return;
    }

    const size_t P = layout.parameters();
    const auto& se = result.statistics.standardError;
    const auto& coverage = result.statistics.coverage;

    const auto list = [&](auto&& value, const Table& t) {
        std::string out = "[";
        for (uint32_t i = 0; i < t.size; i++) {
            out += (i ? ", " : "") + value(t.offset + i);
        }
        return out + "]";
    };

    std::fprintf(f, "{\n  \"epoch\": %zu,\n  \"K\": %.6f,\n  \"train_loss\": %.10f,\n  \"validation_loss\": %.10f,\n  \"validation_loss_rounded\": %.10f,\n  \"validation_mse\": %.10f,\n  \"tables\": {\n",
        result.epoch, result.K, result.trainLoss, result.validationLoss, result.roundedValidationLoss, result.validationMse);

    for (size_t t = 0; t < layout.tables.size(); t++) {
        const auto& table = layout.tables[t];
        const auto value = [&](size_t offset) { return [&, offset](size_t i) { return std::format("{:.0f}", result.params[offset + i]); }; };
        const auto error = [&](size_t offset) { return [&, offset](size_t i) { return se.empty() ? std::string("null") : std::format("{:.2f}", std::min(se[offset + i], 1e9)); }; };
        const auto current = [&](size_t offset) { return [&, offset](size_t i) { return std::format("{:.0f}", layout.current[offset + i]); }; };

        std::fprintf(f, "    \"%s\": {\n", table.name.c_str());
        std::fprintf(f, "      \"mg\": %s,\n", list(value(0), table).c_str());
        std::fprintf(f, "      \"eg\": %s,\n", list(value(P), table).c_str());
        std::fprintf(f, "      \"mg_se\": %s,\n", list(error(0), table).c_str());
        std::fprintf(f, "      \"eg_se\": %s,\n", list(error(P), table).c_str());
        std::fprintf(f, "      \"coverage\": %s,\n", list([&](size_t i) { return coverage.empty() ? std::string("0") : std::to_string(coverage[i]); }, table).c_str());
        std::fprintf(f, "      \"current_mg\": %s,\n", list(current(0), table).c_str());
        std::fprintf(f, "      \"current_eg\": %s\n", list(current(P), table).c_str());
        std::fprintf(f, "    }%s\n", t + 1 < layout.tables.size() ? "," : "");
    }

    std::fprintf(f, "  }\n}\n");
    std::fclose(f);
}

/* per table: how far the tuned values are from the engine's current ones, how well they're
 * determined (median t = |value| / se) and how often the table is used */
inline void writeReport(std::FILE* f, const Layout& layout, const Result& result)
{
    const size_t P = layout.parameters();
    const auto& se = result.statistics.standardError;
    const auto& coverage = result.statistics.coverage;

    std::fprintf(f, "\n%-28s %6s %10s %10s %10s %8s %12s\n", "table", "size", "avg |Δ|", "max |Δ|", "median t", "weak", "avg used");

    for (const auto& table : layout.tables) {
        double sumDelta = 0.0;
        double maxDelta = 0.0;
        size_t weak = 0;
        double used = 0.0;
        std::vector<double> ts;

        for (uint32_t k = 0; k < table.size; k++) {
            const size_t i = table.offset + k;
            used += coverage.empty() ? 0.0 : static_cast<double>(coverage[i]);

            for (const size_t idx : { i, P + i }) {
                const double delta = std::abs(std::round(result.params[idx]) - layout.current[idx]);
                sumDelta += delta;
                maxDelta = std::max(maxDelta, delta);

                if (!se.empty() && std::isfinite(se[idx]) && se[idx] > 0.0) {
                    const double t = std::abs(result.params[idx]) / se[idx];
                    ts.push_back(t);
                    weak += t < 2.0;
                }
            }
        }

        double median = 0.0;
        if (!ts.empty()) {
            std::nth_element(ts.begin(), ts.begin() + static_cast<long>(ts.size() / 2), ts.end());
            median = ts[ts.size() / 2];
        }

        std::fprintf(f, "%-28s %6u %10.1f %10.0f %10.1f %8zu %12s\n", table.name.c_str(), table.size,
            sumDelta / (2.0 * table.size), maxDelta, median, weak,
            std::format("{:.0f}", used / table.size).c_str());
    }

    std::fprintf(f, "\nΔ: tuned (rounded) vs the engine's current values | t: |value| / standard error, weak: t < 2 (mg + eg)\n");
}

}
