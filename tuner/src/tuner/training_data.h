#pragma once

#include "tuner/tuning_parameters.h"

#include "core/bit_board.h"
#include "evaluation/static_evaluation.h"
#include "parsing/fen_parser.h"

#include "fmt/base.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace tuner {

constexpr std::string_view trainingDataPath { TRAINING_DATA_PATH };

struct Term {
    int16_t weight;
    uint16_t index;
};

using GradientArray = std::array<std::array<double, s_nTerms>, s_gamePhases>;
using Terms = std::vector<Term>;
using PFactors = std::array<double, s_gamePhases>;

/* NOTE: pFactors hold everything the evaluation multiplies the mg and eg scores with
 * ie. game phase, eg scale factor and fifty move scaling - this way the linear evaluation
 * and its gradient mirror the static evaluation exactly */
struct TrainingData {
    double result;
    Terms terms;
    std::array<Terms, magic_enum::enum_count<Player>()> safety; /* king safety inputs for each king */
    Terms complexity; /* complexity inputs - applied to the eg score */
    PFactors pFactors;
    double staticEval; /* static evaluation (white's perspective) with the current terms - used to compute K */
};

struct TrainingSet {
    std::vector<TrainingData> training;
    std::vector<TrainingData> validation;
};

/* NOTE: the tracer is a struct of int16 arrays - one entry for each term weight in the same order as the terms */
static_assert(sizeof(evaluation::TermTracer) == s_nTerms * sizeof(int16_t));

Terms createTerms(const evaluation::TermTracer& tracer)
{
    const std::span<const int16_t> traces(reinterpret_cast<const int16_t*>(&tracer), s_nTerms);

    Terms terms;
    for (size_t index = 0; index < traces.size(); index++) {
        if (traces[index] != 0) {
            terms.emplace_back(traces[index], index);
        }
    }

    terms.shrink_to_fit();
    return terms;
}

constexpr std::optional<double> resultFromSv(std::string_view sv)
{
    if (sv == "0.0")
        return 0.0;
    else if (sv == "0.5")
        return 0.5;
    else if (sv == "1.0")
        return 1.0;

    return std::nullopt;
}

inline std::optional<double> parseResult(std::string_view sv)
{
    size_t start_pos = sv.rfind('[');
    size_t end_pos = sv.rfind(']');

    if (start_pos != std::string_view::npos && end_pos != std::string_view::npos && end_pos > start_pos) {
        std::string_view extracted = sv.substr(start_pos + 1, end_pos - start_pos - 1);
        return resultFromSv(extracted);
    }

    return std::nullopt;
}

inline PFactors computePFactors(const BitBoard& board, uint8_t scaleFactor)
{
    const double phase = evaluation::computeGamePhase(board);
    const double mgFactor = phase / s_middleGamePhase;
    const double egFactor = (s_middleGamePhase - phase) / s_middleGamePhase
        * scaleFactor / evaluation::ScaleFactor::Normal;

    /* same scaling towards a draw as the static evaluation applies for the fifty move rule */
    const double fiftyMoveFactor = (200.0 - std::min<int>(board.halfMoves, 100)) / 200.0;

    return { mgFactor * fiftyMoveFactor, egFactor * fiftyMoveFactor };
}

inline std::optional<TrainingSet> unpackTrainingData()
{
    if (!std::filesystem::exists(trainingDataPath)) {
        fmt::println("{} does not exist. Run 'download-training-data.sh' from the 'tuner/scripts' directory", trainingDataPath);
        return std::nullopt;
    }

    std::ifstream file(trainingDataPath.data());
    if (!file) {
        fmt::println("{} could not be opened. Run 'download-training-data.sh' from the 'tuner/scripts' directory", trainingDataPath);
        return std::nullopt;
    }

    TrainingSet set;
    set.training.reserve(s_positions - s_positions / s_validationInterval);
    set.validation.reserve(s_positions / s_validationInterval + 1);

    const size_t printInterval = s_positions / 10;
    size_t count = 0;

    evaluation::StaticEvaluation staticEval {};

    std::string line;
    while (count < s_positions && std::getline(file, line)) {
        /* trace should always be reset between each evaluation */
        evaluation::s_trace = {};
        evaluation::s_safetyTrace = {};
        evaluation::s_complexityTrace = {};

        const auto board = parsing::FenParser::parse(line);
        const auto res = parseResult(line);

        if (!board.has_value() || !res.has_value()) {
            fmt::println("skipping invalid line: {}", line);
            continue;
        }

        const Score score = staticEval.get(*board);

        TrainingData t = {
            .result = *res,
            /* NOTE: must be called after static evaluation to reflect weights of that given eval */
            .terms = createTerms(evaluation::s_trace),
            .safety = { createTerms(evaluation::s_safetyTrace[PlayerWhite]), createTerms(evaluation::s_safetyTrace[PlayerBlack]) },
            .complexity = createTerms(evaluation::s_complexityTrace),
            /* NOTE: the scale factor is computed with the current terms as the strong side depends on the eval */
            .pFactors = computePFactors(*board, staticEval.getLastScaleFactor()),
            .staticEval = static_cast<double>(board->player == PlayerWhite ? score : -score),
        };

        if (count % s_validationInterval == 0) {
            set.validation.push_back(std::move(t));
        } else {
            set.training.push_back(std::move(t));
        }

        if (++count % printInterval == 0) {
            fmt::println("unpacked {:.0f}%..", (100.f / s_positions) * count);
        }
    }

    fmt::println("unpacked {} positions: {} training, {} validation",
        count, set.training.size(), set.validation.size());

    return set;
}
}
