#pragma once

/* writes the tuned parameters as meltdown's tuned_terms.h */

#include "meltune/tuner.h"

#include <fmt/base.h>
#include <fmt/chrono.h>
#include <fmt/ostream.h>

#include <chrono>
#include <cmath>
#include <fstream>
#include <string>

namespace tuner {

inline void writeTunedTerms(const std::string& path, const meltune::Layout& layout, const meltune::Result& result, const meltune::Config& config)
{
    using namespace std::chrono;

    const auto now = floor<minutes>(system_clock::now());
    const auto t = system_clock::to_time_t(now);
    const std::tm tm = *std::localtime(&t);

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        fmt::println(stderr, "Failed to open {}", path);
        return;
    }

    fmt::print(file, R"cpp(#pragma once

/* ===========================================================
   Auto-Generated Tuning Parameters
   -----------------------------------------------------------
   Generated: {:02}/{:02}/{} at {:02}:{:02}
   -----------------------------------------------------------
   Parameters:
     ▸ K-value          = {:.2f}
     ▸ Learning Rate    = {:.2f}
     ▸ Epochs           = {}
     ▸ Error            = {:.8f}
     ▸ Validation error = {:.8f}
   -----------------------------------------------------------
   See the 'tuner/' for more information on how to generate
   =========================================================== */

#include "evaluation/terms.h"

namespace evaluation {{

)cpp",
        tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900, tm.tm_hour, tm.tm_min,
        result.K, config.schedule.learningRate, result.epoch, result.trainLoss, result.validationLoss);

    fmt::print(file, "\nconstexpr Terms s_terms = {{\n");

    const size_t P = layout.parameters();
    for (const auto& table : layout.tables) {
        fmt::print(file, "    .{} = {{ ", table.name);
        for (size_t i = table.offset; i < table.offset + table.size; i++) {
            fmt::print(file, "TermScore({}, {}), ", std::round(result.params[i]) + 0.0, std::round(result.params[P + i]) + 0.0);
        }
        fmt::print(file, "}},\n");
    }

    fmt::print(file, "}};\n}}");
}

}
