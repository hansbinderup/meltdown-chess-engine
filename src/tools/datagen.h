#pragma once

#include "core/move_handling.h"
#include "core/transposition.h"
#include "evaluation/evaluator.h"
#include "evaluation/static_evaluation.h"
#include "interface/outputs.h"
#include "parsing/chess960.h"
#include "parsing/fen_parser.h"
#include "parsing/fen_writer.h"
#include "parsing/piece_parsing.h"
#include "syzygy/syzygy.h"

#include <fmt/format.h>
#include <fmt/os.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace tools {

/* generates training data for the tuner by playing self-play games
 *
 * each game starts with a few random moves and is played with a fixed amount of nodes per move
 * a share of the games can start from Chess960 (FRC) or double Chess960 (DFRC) positions for more varied data
 * quiet positions are recorded and labelled with the result of the game - a sample of them is
 * written to the output file in the tuner's format: "<fen> [<result>] <score>"
 *   result: 1.0 (white won), 0.5 (draw) or 0.0 (black won)
 *   score:  search score from white's perspective (for blended labels)
 *
 * after each game a line of json with stats about the game is printed - used by the datagen tool
 * NOTE: the transposition table and the time manager are static, so only one game can be played
 *       per process - run multiple processes with different seeds to generate in parallel */
struct DatagenConfig {
    std::string output { "datagen.book" };
    uint64_t games { 1000 };
    uint64_t seed { 1 };

    /* soft node limit per move - picked randomly between min and max for each game */
    uint64_t minNodes { 20000 };
    uint64_t maxNodes { 20000 };

    /* each side gets its own node limit (both picked between min and max) - games between engines of
     * different strength are decided more often, equal strength self-play draws a lot */
    bool nodesPerSide { false };

    /* amount of random moves played from the start position */
    uint8_t minRandomPlies { 6 };
    uint8_t maxRandomPlies { 10 };

    /* share of games (percent) that start from a random Chess960 position instead of the standard one */
    uint8_t frcPercent { 40 };

    /* share of the Chess960 games (percent) where black gets another setup than white (double Chess960) */
    uint8_t dfrcPercent { 50 };

    /* max amount of recorded positions for each game */
    uint16_t positionsPerGame { 10 };

    /* strength (percent) of the phase balancing of the kept positions - 0 keeps a uniform random sample
     * games pass through the middle game phases quickly (trades remove 2-8 phase points at once), so a
     * uniform sample has few of those positions. Kept positions are sampled with weight (1 / frequency
     * of their phase among all recorded positions so far) ^ strength, which flattens the distribution */
    uint8_t phaseBalancePercent { 100 };

    /* share (percent) of the kept positions that is written for drawn games */
    uint8_t drawKeepPercent { 100 };

    /* max share (percent) of drawn positions in the output - self-play between equal engines draws
     * 36-55% of the games (more with more nodes), where lichess data has ~20% drawn positions. Extra
     * draws shrink the tuned evaluation and cost Elo. Drawn games only write positions while the drawn
     * share of this process' output stays at or below this - 100 disables it */
    uint8_t maxDrawPercent { 20 };

    /* positions before this ply (counted from the start position, random moves included) are not
     * recorded - they are close to the start position and teach the evaluation little */
    uint16_t minRecordPly { 16 };

    /* the opening is discarded if the position after the random moves is too unbalanced */
    Score maxOpeningScore { 150 };

    /* positions with a score beyond this are already decided and are not recorded */
    Score maxRecordScore { 1500 };

    /* win adjudication: |score| >= winScore for winPlies consecutive plies */
    Score winScore { 800 };
    uint16_t winPlies { 8 };

    /* draw adjudication: |score| <= drawScore for drawPlies consecutive plies after drawMinPly */
    Score drawScore { 10 };
    uint16_t drawPlies { 16 };
    uint16_t drawMinPly { 80 };

    std::size_t hashMb { 16 };
    std::string syzygyPath {};

    /* parses "key=value" arguments - returns the invalid argument if any */
    std::optional<std::string_view> parse(std::string_view arg)
    {
        const auto separator = arg.find('=');
        if (separator == std::string_view::npos) {
            return arg;
        }

        const auto key = arg.substr(0, separator);
        const auto value = arg.substr(separator + 1);

        if (key == "output") {
            output = value;
            return std::nullopt;
        }

        if (key == "syzygy") {
            syzygyPath = value;
            return std::nullopt;
        }

        const auto number = parsing::to_number(value);
        if (!number.has_value() || *number < 0) {
            return arg;
        }

        if (key == "games") {
            games = *number;
        } else if (key == "seed") {
            seed = *number;
        } else if (key == "nodes") {
            minNodes = maxNodes = *number;
        } else if (key == "minnodes") {
            minNodes = *number;
        } else if (key == "maxnodes") {
            maxNodes = *number;
        } else if (key == "minrandom") {
            minRandomPlies = *number;
        } else if (key == "maxrandom") {
            maxRandomPlies = *number;
        } else if (key == "positions") {
            positionsPerGame = *number;
        } else if (key == "frc" && *number <= 100) {
            frcPercent = *number;
        } else if (key == "dfrc" && *number <= 100) {
            dfrcPercent = *number;
        } else if (key == "sidenodes" && *number <= 1) {
            nodesPerSide = *number == 1;
        } else if (key == "openingscore" && *number <= s_maxScore) {
            maxOpeningScore = *number;
        } else if (key == "winscore" && *number <= s_maxScore) {
            winScore = *number;
        } else if (key == "winplies") {
            winPlies = *number;
        } else if (key == "drawscore" && *number <= s_maxScore) {
            drawScore = *number;
        } else if (key == "drawplies") {
            drawPlies = *number;
        } else if (key == "drawminply") {
            drawMinPly = *number;
        } else if (key == "drawkeep" && *number <= 100) {
            drawKeepPercent = *number;
        } else if (key == "drawshare" && *number <= 100) {
            maxDrawPercent = *number;
        } else if (key == "minply") {
            minRecordPly = *number;
        } else if (key == "balance" && *number <= 100) {
            phaseBalancePercent = *number;
        } else if (key == "hash") {
            hashMb = *number;
        } else {
            return arg;
        }

        return std::nullopt;
    }
};

inline std::vector<movegen::Move> getLegalMoves(const BitBoard& board)
{
    movegen::ValidMoves moves;
    core::getAllMoves<movegen::MovePseudoLegal>(board, moves);

    std::vector<movegen::Move> legalMoves;
    for (const auto move : moves) {
        if (!core::isKingAttacked(core::performMove(board, move), board.player)) {
            legalMoves.push_back(move);
        }
    }

    return legalMoves;
}

class Datagen {
public:
    enum class Reason {
        Checkmate,
        Stalemate,
        Repetition,
        FiftyMoves,
        Material,
        Syzygy,
        AdjudicatedWin,
        AdjudicatedDraw,
        MaxPlies,
    };

    enum class Start {
        Standard,
        Chess960,
        DoubleChess960,
    };

    static int run(const DatagenConfig& config)
    {
        Datagen datagen(config);
        return datagen.generate();
    }

private:
    explicit Datagen(const DatagenConfig& config)
        : m_config(config)
        , m_rng(config.seed)
    {
    }

    struct Record {
        std::string fen;
        Score score; /* white's perspective */
        uint8_t phase;
    };

    struct GameResult {
        double result; /* white's perspective */
        Reason reason;
        uint16_t plies;
    };

    int generate()
    {
        if (m_config.minNodes == 0 || m_config.maxNodes < m_config.minNodes || m_config.maxRandomPlies < m_config.minRandomPlies) {
            fmt::println(stderr, "invalid datagen config");
            return 1;
        }

        if (!m_config.syzygyPath.empty() && !syzygy::init(m_config.syzygyPath)) {
            fmt::println(stderr, "failed to load syzygy tables from {}", m_config.syzygyPath);
            return 1;
        }

        auto output = fmt::output_file(m_config.output, fmt::file::WRONLY | fmt::file::CREATE | fmt::file::APPEND);

        /* search info would mix with the game stats */
        interface::setSearchInfoEnabled(false);
        core::TranspositionTable::setSizeMb(m_config.hashMb);

        for (uint64_t game = 0; game < m_config.games; game++) {
            const auto start = std::chrono::steady_clock::now();
            std::uniform_int_distribution<uint64_t> nodeLimit(m_config.minNodes, m_config.maxNodes);
            const uint64_t nodes = nodeLimit(m_rng);
            const uint64_t blackNodes = m_config.nodesPerSide ? nodeLimit(m_rng) : nodes;

            uint32_t discardedOpenings = 0;
            std::optional<BitBoard> opening;
            while (!(opening = playOpening()).has_value()) {
                discardedOpenings++;
            }

            /* NOTE: the castling setup of the opening is kept until the next opening is parsed */

            m_records.clear();
            const auto gameResult = playGame(*opening, nodes, blackNodes);

            /* keep a sample of the recorded positions - the kept ones are moved to the front */
            const size_t recorded = m_records.size();
            const size_t kept = keptPositions(recorded, gameResult.result);
            sampleRecords(kept);

            if (gameResult.result == 0.5) {
                m_drawnWritten += kept;
            } else {
                m_decisiveWritten += kept;
            }

            std::array<uint32_t, s_middleGamePhase + 1> phases {};
            for (size_t i = 0; i < kept; i++) {
                const auto& record = m_records[i];
                output.print("{} [{:.1f}] {}\n", record.fen, gameResult.result, record.score);
                phases[record.phase]++;
            }
            output.flush();

            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
            fmt::println(R"({{"game": {}, "result": {:.1f}, "reason": "{}", "plies": {}, "recorded": {}, "kept": {}, "nodes": {}, "discarded_openings": {}, "start": "{}", "ms": {}, "phases": [{}]}})",
                game + 1, gameResult.result, magic_enum::enum_name(gameResult.reason), gameResult.plies, recorded, kept,
                nodes, discardedOpenings, magic_enum::enum_name(m_start), elapsed.count(), fmt::join(phases, ", "));
            fflush(stdout);
        }

        return 0;
    }

    /* amount of positions to keep from a game - drawn games keep fewer (see DatagenConfig)
     * the drawkeep fraction is rounded randomly, so the expected amount is exact */
    size_t keptPositions(size_t recorded, double result)
    {
        size_t kept = std::min<size_t>(recorded, m_config.positionsPerGame);
        if (result != 0.5) {
            return kept;
        }

        if (m_config.drawKeepPercent < 100) {
            const double expected = kept * (m_config.drawKeepPercent / 100.0);
            const auto whole = static_cast<size_t>(expected);
            kept = whole + (std::uniform_real_distribution<double>(0.0, 1.0)(m_rng) < expected - whole ? 1 : 0);
        }

        if (m_config.maxDrawPercent < 100) {
            /* drawn positions allowed so far: drawn / (drawn + decisive) <= share */
            const double share = m_config.maxDrawPercent / 100.0;
            const double allowed = share / (1.0 - share) * static_cast<double>(m_decisiveWritten) - static_cast<double>(m_drawnWritten);
            kept = std::min(kept, static_cast<size_t>(std::max(allowed, 0.0)));
        }

        return kept;
    }

    /* keeps a sample of `count` recorded positions at the front, balanced by game phase (see DatagenConfig)
     * NOTE: with phase balancing only the sample is left in m_records */
    void sampleRecords(size_t count)
    {
        if (m_config.phaseBalancePercent == 0) {
            std::shuffle(m_records.begin(), m_records.end(), m_rng);
            return;
        }

        for (const auto& record : m_records) {
            m_recordedPhases[record.phase]++;
        }

        uint64_t total = 0;
        for (const auto recorded : m_recordedPhases) {
            total += recorded;
        }

        /* weighted sampling without replacement (Efraimidis-Spirakis): keep the largest u^(1/weight) */
        const double strength = m_config.phaseBalancePercent / 100.0;
        std::uniform_real_distribution<double> uniform(0.0, 1.0);

        std::vector<std::pair<double, size_t>> keys;
        keys.reserve(m_records.size());
        for (size_t i = 0; i < m_records.size(); i++) {
            const double frequency = static_cast<double>(m_recordedPhases[m_records[i].phase]) / total;
            const double weight = std::pow(1.0 / frequency, strength);
            keys.emplace_back(std::pow(uniform(m_rng), 1.0 / weight), i);
        }

        std::partial_sort(keys.begin(), keys.begin() + count, keys.end(), std::greater<> {});

        std::vector<Record> sampled;
        sampled.reserve(count);
        for (size_t i = 0; i < count; i++) {
            sampled.push_back(std::move(m_records[keys[i].second]));
        }

        m_records = std::move(sampled);
    }

    /* picks the start position of the game - parsing it also sets the castling setup for Chess960 */
    BitBoard pickStartPosition()
    {
        std::uniform_int_distribution<int> percent(0, 99);
        m_start = Start::Standard;

        /* NOTE: no random numbers are drawn without Chess960, so runs with frc=0 are unchanged */
        if (m_config.frcPercent == 0 || percent(m_rng) >= m_config.frcPercent) {
            return parsing::FenParser::parse(s_startPosFen).value();
        }

        std::uniform_int_distribution<uint16_t> index(0, parsing::s_chess960Positions - 1);
        const uint16_t white = index(m_rng);
        uint16_t black = white;

        m_start = Start::Chess960;
        if (m_config.dfrcPercent > 0 && percent(m_rng) < m_config.dfrcPercent) {
            black = index(m_rng);
            m_start = Start::DoubleChess960;
        }

        return parsing::FenParser::parse(parsing::chess960StartFen(white, black)).value();
    }

    /* plays random moves from the start position - fails if the game ends or the position is unbalanced */
    std::optional<BitBoard> playOpening()
    {
        BitBoard board = pickStartPosition();

        const auto plies = std::uniform_int_distribution<int>(m_config.minRandomPlies, m_config.maxRandomPlies)(m_rng);
        m_openingPlies = plies;
        for (int ply = 0; ply < plies; ply++) {
            const auto moves = getLegalMoves(board);
            if (moves.empty()) {
                return std::nullopt;
            }

            const auto index = std::uniform_int_distribution<size_t>(0, moves.size() - 1)(m_rng);
            board = core::performMove(board, moves[index]);
        }

        if (getLegalMoves(board).empty()) {
            return std::nullopt;
        }

        newGame();
        const auto [move, score] = search(board, m_config.minNodes);
        if (move.isNull() || std::abs(score) > m_config.maxOpeningScore) {
            return std::nullopt;
        }

        return board;
    }

    void newGame()
    {
        core::TranspositionTable::clear();
        m_evaluator.reset();
        m_hashes.clear();
    }

    /* returns the best move and its score from the side to move's perspective */
    std::pair<movegen::Move, Score> search(const BitBoard& board, uint64_t nodes)
    {
        m_evaluator.resetTiming();
        TimeManager::setNodeLimits(nodes, nodes * 5);

        const auto move = m_evaluator.getBestMove(board);
        return { move, m_evaluator.getLastScore() };
    }

    bool isRepetition(const BitBoard& board) const
    {
        /* only positions since the last irreversible move can repeat */
        uint8_t count = 0;
        const size_t reversible = std::min<size_t>(board.halfMoves, m_hashes.size());
        for (size_t i = m_hashes.size() - reversible; i < m_hashes.size(); i++) {
            if (m_hashes[i] == board.hash && ++count >= 2) {
                return true;
            }
        }

        return false;
    }

    GameResult playGame(BitBoard board, uint64_t whiteNodes, uint64_t blackNodes)
    {
        constexpr uint16_t maxPlies = 600;

        newGame();

        uint16_t winCount = 0;
        uint16_t drawCount = 0;

        for (uint16_t ply = 0; ply < maxPlies; ply++) {
            const auto moves = getLegalMoves(board);
            const bool inCheck = core::isKingAttacked(board);
            const double sideToMoveLoss = board.player == PlayerWhite ? 0.0 : 1.0;

            if (moves.empty()) {
                return inCheck
                    ? GameResult { sideToMoveLoss, Reason::Checkmate, ply }
                    : GameResult { 0.5, Reason::Stalemate, ply };
            }

            if (board.halfMoves >= 100) {
                return { 0.5, Reason::FiftyMoves, ply };
            }

            if (board.hasInsufficientMaterial()) {
                return { 0.5, Reason::Material, ply };
            }

            if (isRepetition(board)) {
                return { 0.5, Reason::Repetition, ply };
            }

            if (board.castlingRights == 0) {
                const auto wdl = syzygy::probeWdl(board);
                if (wdl == syzygy::WdlResultWin || wdl == syzygy::WdlResultLoss || wdl == syzygy::WdlResultDraw) {
                    const double result = wdl == syzygy::WdlResultDraw ? 0.5
                        : wdl == syzygy::WdlResultWin                  ? 1.0 - sideToMoveLoss
                                                                       : sideToMoveLoss;
                    return { result, Reason::Syzygy, ply };
                }
            }

            const auto [move, score] = search(board, board.player == PlayerWhite ? whiteNodes : blackNodes);
            const Score whiteScore = board.player == PlayerWhite ? score : -score;

            /* quiet positions only - the static evaluation can't judge tactics */
            const bool isQuiet = !inCheck && !move.isCapture() && !move.isPromotionMove();
            const bool recordPly = m_openingPlies + ply >= m_config.minRecordPly;
            if (isQuiet && recordPly && std::abs(whiteScore) < m_config.maxRecordScore) {
                m_records.emplace_back(parsing::toFen(board), whiteScore, evaluation::computeGamePhase(board));
            }

            winCount = std::abs(score) >= m_config.winScore ? winCount + 1 : 0;
            drawCount = ply >= m_config.drawMinPly && std::abs(score) <= m_config.drawScore ? drawCount + 1 : 0;

            if (winCount >= m_config.winPlies) {
                return { whiteScore > 0 ? 1.0 : 0.0, Reason::AdjudicatedWin, ply };
            }

            if (drawCount >= m_config.drawPlies) {
                return { 0.5, Reason::AdjudicatedDraw, ply };
            }

            m_evaluator.updateRepetition(board.hash);
            m_hashes.push_back(board.hash);
            board = core::performMove(board, move);
        }

        return { 0.5, Reason::MaxPlies, maxPlies };
    }

    const DatagenConfig& m_config;
    std::mt19937_64 m_rng;
    evaluation::Evaluator m_evaluator {};
    Start m_start { Start::Standard };
    uint16_t m_openingPlies { 0 }; /* random moves played before the game */
    uint64_t m_drawnWritten { 0 };
    uint64_t m_decisiveWritten { 0 };

    /* recorded positions per game phase in this process - starts at 1 to avoid divisions by zero */
    std::array<uint64_t, s_middleGamePhase + 1> m_recordedPhases = [] {
        std::array<uint64_t, s_middleGamePhase + 1> phases {};
        phases.fill(1);
        return phases;
    }();

    std::vector<uint64_t> m_hashes {};
    std::vector<Record> m_records {};
};

}
