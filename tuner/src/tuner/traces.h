#pragma once

/* turns meltdown's evaluation of a book of positions into meltune traces */

#include "core/bit_board.h"
#include "evaluation/static_evaluation.h"
#include "evaluation/term_tracer.h"
#include "parsing/fen_parser.h"

#include "meltune/dataset.h"

#include "fmt/base.h"

#include <charconv>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

namespace tuner {

/* the terms of the evaluation with the values the engine currently uses (tuned_terms.h) */
inline meltune::Layout createLayout()
{
    auto layout = meltune::Layout::fromInfos(evaluation::s_termInfos);

    const auto* terms = reinterpret_cast<const evaluation::TermScore*>(&evaluation::s_terms);
    for (size_t i = 0; i < evaluation::s_termCount; i++) {
        layout.setCurrent(i, terms[i].mg(), terms[i].eg());
    }

    return layout;
}

struct BookEntry {
    float result;
    std::optional<float> score;
};

/* "<fen> [<result>]" or "<fen> [<result>] <score>" (datagen output - score is white's pov in engine units) */
inline std::optional<BookEntry> parseBookEntry(std::string_view line)
{
    const size_t open = line.rfind('[');
    const size_t close = line.rfind(']');
    if (open == std::string_view::npos || close == std::string_view::npos || close < open) {
        return std::nullopt;
    }

    const std::string_view result = line.substr(open + 1, close - open - 1);
    BookEntry entry {};
    if (result == "1.0" || result == "1") {
        entry.result = 1.0f;
    } else if (result == "0.5") {
        entry.result = 0.5f;
    } else if (result == "0.0" || result == "0") {
        entry.result = 0.0f;
    } else {
        return std::nullopt;
    }

    std::string_view rest = line.substr(close + 1);
    while (!rest.empty() && rest.front() == ' ') {
        rest.remove_prefix(1);
    }

    int score = 0;
    const auto [ptr, ec] = std::from_chars(rest.data(), rest.data() + rest.size(), score);
    if (ec == std::errc() && ptr != rest.data()) {
        entry.score = static_cast<float>(score);
    }

    return entry;
}

/* everything the static evaluation multiplies the mg and eg scores with: game phase, eg scale factor
 * and fifty move scaling - this way the linear evaluation mirrors the static evaluation exactly */
inline std::pair<float, float> computeFactors(const BitBoard& board, uint8_t scaleFactor)
{
    const double phase = evaluation::computeGamePhase(board);
    const double mgFactor = phase / s_middleGamePhase;
    const double egFactor = (s_middleGamePhase - phase) / s_middleGamePhase * scaleFactor / static_cast<double>(evaluation::ScaleFactor::Normal);
    const double fiftyMoveFactor = (200.0 - std::min<int>(board.halfMoves, 100)) / 200.0;

    return { static_cast<float>(mgFactor * fiftyMoveFactor), static_cast<float>(egFactor * fiftyMoveFactor) };
}

/* calls sink(info, trace) for each valid position of the book */
template<typename Sink>
size_t traceBook(const std::string& path, size_t maxPositions, Sink&& sink)
{
    std::ifstream file(path);
    if (!file) {
        fmt::println("{} could not be opened. Run 'download-training-data.sh' from the 'tuner/scripts' directory", path);
        return 0;
    }

    evaluation::StaticEvaluation staticEval {};
    size_t count = 0;
    size_t skipped = 0;

    std::string line;
    while (count < maxPositions && std::getline(file, line)) {
        /* trace should always be reset between each evaluation */
        evaluation::s_trace = {};

        const auto board = parsing::FenParser::parse(line);
        const auto entry = parseBookEntry(line);
        if (!board.has_value() || !entry.has_value()) {
            if (skipped++ < 10) {
                fmt::println("skipping invalid line: {}", line);
            }
            continue;
        }

        const Score score = staticEval.get(*board);

        /* NOTE: the scale factor is computed with the current terms as the strong side depends on the eval */
        const auto [mgFactor, egFactor] = computeFactors(*board, staticEval.getLastScaleFactor());

        const meltune::PositionInfo info {
            .result = entry->result,
            .score = entry->score.value_or(std::numeric_limits<float>::quiet_NaN()),
            .mgFactor = mgFactor,
            .egFactor = egFactor,
            .offset = 0.0f,
            .staticEval = static_cast<float>(board->player == PlayerWhite ? score : -score),
        };

        sink(info, meltune::flatTrace(evaluation::s_trace));

        if (++count % 1000000 == 0) {
            fmt::println("traced {} positions..", count);
        }
    }

    if (skipped > 0) {
        fmt::println("skipped {} invalid lines", skipped);
    }

    return count;
}

}
