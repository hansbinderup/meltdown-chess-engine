#pragma once

#include "core/move_handling.h"
#include "evaluation/static_evaluation.h"
#include "parsing/fen_parser.h"
#include "parsing/input_parsing.h"

#include <fmt/format.h>
#include <fmt/os.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

namespace tools {

/* checks how "quiet" the positions of a training book are
 *
 * the tuner fits the static evaluation, so a position where a capture or promotion changes the
 * score is a mislabelled sample. For each position this runs a plain quiescence search (captures and
 * promotions, no pruning) and compares it with the static evaluation - delta = qsearch - static >= 0
 *
 * prints the share of positions in check and per delta bucket. With output=<path> the positions in
 * the book that are not in check and have delta <= maxdelta are written unchanged to that file
 *
 * usage: meltdown-chess-engine quietcheck book=<path> [output=<path>] [maxdelta=0] [limit=0] */
struct QuietCheckConfig {
    std::string book {};
    std::string output {};
    Score maxDelta { 0 };
    uint64_t limit { 0 }; /* max positions to read, 0 = all */

    /* parses "key=value" arguments - returns the invalid argument if any */
    std::optional<std::string_view> parse(std::string_view arg)
    {
        const auto separator = arg.find('=');
        if (separator == std::string_view::npos) {
            return arg;
        }

        const auto key = arg.substr(0, separator);
        const auto value = arg.substr(separator + 1);

        if (key == "book") {
            book = value;
            return std::nullopt;
        }

        if (key == "output") {
            output = value;
            return std::nullopt;
        }

        const auto number = parsing::to_number(value);
        if (!number.has_value() || *number < 0) {
            return arg;
        }

        if (key == "maxdelta" && *number <= s_maxScore) {
            maxDelta = *number;
        } else if (key == "limit") {
            limit = *number;
        } else {
            return arg;
        }

        return std::nullopt;
    }
};

class QuietCheck {
public:
    static int run(const QuietCheckConfig& config)
    {
        QuietCheck check(config);
        return check.process();
    }

private:
    explicit QuietCheck(const QuietCheckConfig& config)
        : m_config(config)
    {
    }

    /* upper bounds of the delta buckets (engine units) - the last bucket is everything above */
    static constexpr std::array<Score, 6> s_buckets { 0, 5, 10, 25, 50, 100 };

    /* qsearch nodes per position before the position is counted as aborted */
    static constexpr uint64_t s_nodeLimit { 100'000 };

    /* the fen is the start of the line - books append the result and score after it:
     * "<fen> [1.0] 37", "<fen> c9 \"1-0\";" or "<fen> | 37 | 1.0" */
    static std::string_view extractFen(std::string_view line)
    {
        size_t end = line.size();
        for (const auto token : { std::string_view(" ["), std::string_view(" |"), std::string_view(" c9"), std::string_view(";") }) {
            end = std::min(end, line.find(token));
        }

        return line.substr(0, end);
    }

    int process()
    {
        if (m_config.book.empty()) {
            fmt::println(stderr, "usage: quietcheck book=<path> [output=<path>] [maxdelta=0] [limit=0]");
            return 1;
        }

        std::ifstream input(m_config.book);
        if (!input) {
            fmt::println(stderr, "failed to open {}", m_config.book);
            return 1;
        }

        std::optional<fmt::ostream> output;
        if (!m_config.output.empty()) {
            output.emplace(fmt::output_file(m_config.output));
        }

        uint64_t positions = 0;
        uint64_t invalid = 0;
        uint64_t inCheck = 0;
        uint64_t aborted = 0;
        uint64_t written = 0;
        double totalDelta = 0.0;
        std::array<uint64_t, s_buckets.size() + 1> buckets {};

        std::string line;
        while (std::getline(input, line)) {
            if (m_config.limit != 0 && positions >= m_config.limit) {
                break;
            }

            const auto board = parsing::FenParser::parse(extractFen(line));
            if (!board.has_value()) {
                invalid++;
                continue;
            }

            positions++;
            if (core::isKingAttacked(*board)) {
                inCheck++;
                continue;
            }

            m_nodes = 0;
            const Score staticEval = m_eval.get(*board);
            const Score qsearch = quiescence(*board, s_minScore, s_maxScore);
            if (m_nodes >= s_nodeLimit) {
                aborted++;
                continue;
            }

            const Score delta = qsearch - staticEval;
            totalDelta += delta;

            const auto bucket = std::ranges::find_if(s_buckets, [delta](Score bound) { return delta <= bound; }) - s_buckets.begin();
            buckets[bucket]++;

            if (output.has_value() && delta <= m_config.maxDelta) {
                output->print("{}\n", line);
                written++;
            }

            if (positions % 1'000'000 == 0) {
                fmt::println(stderr, "{} positions..", positions);
            }
        }

        const auto share = [positions](uint64_t count) {
            return positions == 0 ? 0.0 : 100.0 * static_cast<double>(count) / static_cast<double>(positions);
        };

        const uint64_t searched = positions - inCheck - aborted;
        fmt::println("book:      {}", m_config.book);
        fmt::println("positions: {} ({} invalid lines skipped)", positions, invalid);
        fmt::println("in check:  {} ({:.2f}%)", inCheck, share(inCheck));
        fmt::println("aborted:   {} ({:.2f}%) - qsearch over {} nodes", aborted, share(aborted), s_nodeLimit);
        fmt::println("avg delta: {:.2f} (qsearch - static eval, engine units)", searched == 0 ? 0.0 : totalDelta / static_cast<double>(searched));
        fmt::println("delta buckets (share of all positions):");
        for (size_t i = 0; i < buckets.size(); i++) {
            const auto label = i == 0  ? std::string("0 (quiet)")
                : i < s_buckets.size() ? fmt::format("{}..{}", s_buckets[i - 1] + 1, s_buckets[i])
                                       : fmt::format("> {}", s_buckets.back());
            fmt::println("  {:>12}: {:>10} ({:.2f}%)", label, buckets[i], share(buckets[i]));
        }

        if (output.has_value()) {
            fmt::println("written:   {} ({:.2f}%) to {} (not in check, delta <= {})", written, share(written), m_config.output, m_config.maxDelta);
        }

        return 0;
    }

    /* plain quiescence search: stand pat, then captures and promotions - side to move's perspective */
    Score quiescence(const BitBoard& board, Score alpha, Score beta)
    {
        m_nodes++;

        const Score standPat = m_eval.get(board);
        if (standPat >= beta || m_nodes >= s_nodeLimit) {
            return standPat;
        }

        alpha = std::max(alpha, standPat);
        Score best = standPat;

        movegen::ValidMoves moves;
        core::getAllMoves<movegen::MoveNoisy>(board, moves);

        for (const auto move : moves) {
            const BitBoard next = core::performMove(board, move);
            if (core::isKingAttacked(next, board.player)) {
                continue;
            }

            const Score score = -quiescence(next, -beta, -alpha);
            if (score > best) {
                best = score;
            }

            if (score >= beta) {
                break;
            }

            alpha = std::max(alpha, score);
        }

        return best;
    }

    const QuietCheckConfig& m_config;
    evaluation::StaticEvaluation m_eval {};
    uint64_t m_nodes { 0 };
};

}
