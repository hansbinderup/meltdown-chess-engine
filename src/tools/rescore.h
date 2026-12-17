#pragma once

#include "core/transposition.h"
#include "evaluation/evaluator.h"
#include "interface/outputs.h"
#include "parsing/fen_parser.h"
#include "parsing/input_parsing.h"

#include <fmt/format.h>
#include <fmt/os.h>

#include <bit>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

namespace tools {

/* updates the search scores of an existing training book with the current engine
 *
 * the game results stay as they are - only the score used for blended labels (--lambda in the tuner)
 * is replaced by a new search of every position. When the engine gets stronger, a book can be
 * rescored instead of generated again
 *
 * input lines can be any book format the tuner reads: "<fen> [<result>] <score>", "<fen> [<result>]",
 * "<fen> c9 \"1-0\";" or "<fen> | <score> | <wdl>" - output is always "<fen> [<result>] <score>"
 * with the score from white's perspective
 *
 * part/parts split the work between processes: this process rescores the lines where
 * line index % parts == part, so N processes with part=0..N-1 together rescore the whole book
 *
 * progress is printed as a line of json for every 1000 positions - used by the datagen tool */
struct RescoreConfig {
    std::string input {};
    std::string output {};
    uint64_t nodes { 20000 };
    uint64_t part { 0 };
    uint64_t parts { 1 };
    std::size_t hashMb { 16 };

    /* parses "key=value" arguments - returns the invalid argument if any */
    std::optional<std::string_view> parse(std::string_view arg)
    {
        const auto separator = arg.find('=');
        if (separator == std::string_view::npos) {
            return arg;
        }

        const auto key = arg.substr(0, separator);
        const auto value = arg.substr(separator + 1);

        if (key == "input") {
            input = value;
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

        if (key == "nodes" && *number > 0) {
            nodes = *number;
        } else if (key == "part") {
            part = *number;
        } else if (key == "parts" && *number > 0) {
            parts = *number;
        } else if (key == "hash" && *number > 0) {
            hashMb = *number;
        } else {
            return arg;
        }

        return std::nullopt;
    }
};

class Rescore {
public:
    static int run(const RescoreConfig& config)
    {
        Rescore rescore(config);
        return rescore.process();
    }

private:
    explicit Rescore(const RescoreConfig& config)
        : m_config(config)
    {
    }

    struct Entry {
        std::string_view fen;
        std::string_view result; /* "1.0", "0.5" or "0.0" */
    };

    /* splits a book line into the fen and the game result - nullopt if the line has no result */
    static std::optional<Entry> parseLine(std::string_view line)
    {
        /* "<fen> [<result>] <score>" or "<fen> [<result>]" */
        if (const auto open = line.find(" ["); open != std::string_view::npos) {
            const auto close = line.find(']', open);
            if (close == std::string_view::npos) {
                return std::nullopt;
            }

            const auto result = line.substr(open + 2, close - open - 2);
            return Entry { line.substr(0, open), normalizeResult(result) };
        }

        /* "<fen> | <score> | <wdl>" */
        if (const auto bar = line.find(" |"); bar != std::string_view::npos) {
            const auto last = line.rfind('|');
            auto result = line.substr(last + 1);
            while (!result.empty() && result.front() == ' ') {
                result.remove_prefix(1);
            }
            while (!result.empty() && (result.back() == ' ' || result.back() == '\r')) {
                result.remove_suffix(1);
            }

            return Entry { line.substr(0, bar), normalizeResult(result) };
        }

        /* "<fen> c9 \"1-0\";" */
        if (const auto c9 = line.find(" c9"); c9 != std::string_view::npos) {
            const auto tail = line.substr(c9);
            const std::string_view result = tail.find("1-0") != std::string_view::npos ? "1.0"
                : tail.find("0-1") != std::string_view::npos                           ? "0.0"
                : tail.find("1/2") != std::string_view::npos                           ? "0.5"
                                                                                       : "";
            return Entry { line.substr(0, c9), result };
        }

        return std::nullopt;
    }

    static std::string_view normalizeResult(std::string_view result)
    {
        if (result == "1" || result == "1.0") {
            return "1.0";
        }
        if (result == "0" || result == "0.0") {
            return "0.0";
        }
        if (result == "0.5" || result == ".5") {
            return "0.5";
        }
        return "";
    }

    int process()
    {
        if (m_config.input.empty() || m_config.output.empty() || m_config.part >= m_config.parts) {
            fmt::println(stderr, "usage: rescore input=<book> output=<book> [nodes=20000] [part=0 parts=1] [hash=16]");
            return 1;
        }

        std::ifstream input(m_config.input);
        if (!input) {
            fmt::println(stderr, "failed to open {}", m_config.input);
            return 1;
        }

        auto output = fmt::output_file(m_config.output);

        /* search info would mix with the progress lines */
        interface::setSearchInfoEnabled(false);
        core::TranspositionTable::setSizeMb(m_config.hashMb);

        const auto start = std::chrono::steady_clock::now();
        uint64_t index = 0;
        uint64_t rescored = 0;
        uint64_t skipped = 0;

        const auto printProgress = [&](bool done) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
            fmt::println(R"({{"rescored": {}, "skipped": {}, "ms": {}, "done": {}}})", rescored, skipped, elapsed.count(), done);
            fflush(stdout);
        };

        std::string line;
        while (std::getline(input, line)) {
            if (index++ % m_config.parts != m_config.part) {
                continue;
            }

            const auto entry = parseLine(line);
            const auto board = entry.has_value() && !entry->result.empty() ? parsing::FenParser::parse(entry->fen) : std::nullopt;
            /* the search assumes one king per side - skip broken positions instead of crashing */
            const bool validKings = board.has_value() && std::popcount(board->pieces(WhiteKing)) == 1 && std::popcount(board->pieces(BlackKing)) == 1;
            if (!validKings) {
                skipped++;
                continue;
            }

            /* positions are unrelated - start each search fresh so the scores don't depend on the order */
            core::TranspositionTable::clear();
            m_evaluator.reset();
            TimeManager::setNodeLimits(m_config.nodes, m_config.nodes * 5);

            const auto move = m_evaluator.getBestMove(*board);
            if (move.isNull()) {
                /* checkmate or stalemate - nothing to search */
                skipped++;
                continue;
            }

            const Score score = m_evaluator.getLastScore();
            const Score whiteScore = board->player == PlayerWhite ? score : -score;
            output.print("{} [{}] {}\n", entry->fen, entry->result, whiteScore);
            rescored++;

            if (rescored % 1000 == 0) {
                printProgress(false);
            }
        }

        output.flush();
        printProgress(true);
        return 0;
    }

    const RescoreConfig& m_config;
    evaluation::Evaluator m_evaluator {};
};

}
