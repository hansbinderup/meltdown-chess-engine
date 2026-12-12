#pragma once

/*
 * mtune - observers
 *
 *   Dashboard:     live terminal dashboard (redrawn in place) - falls back to plain lines without a terminal
 *   JsonlLogger:   one json object per epoch / checkpoint, for plotting or a dashboard of your own
 *   Observers:     forwards to several observers
 */

#include "mtune/tuner.h"

#include <algorithm>
#include <cstdio>
#include <deque>
#include <format>
#include <numeric>
#include <string>
#include <unistd.h>
#include <vector>

namespace mtune {

namespace detail {

inline std::string formatDuration(double seconds)
{
    const auto s = static_cast<long>(seconds);
    if (s >= 3600) {
        return std::format("{}:{:02}:{:02}", s / 3600, (s / 60) % 60, s % 60);
    }

    return std::format("{:02}:{:02}", s / 60, s % 60);
}

inline std::string formatCount(double value)
{
    if (value >= 1e9)
        return std::format("{:.2f}G", value / 1e9);
    if (value >= 1e6)
        return std::format("{:.2f}M", value / 1e6);
    if (value >= 1e3)
        return std::format("{:.1f}k", value / 1e3);
    return std::format("{:.0f}", value);
}

inline std::string bar(double fraction, int width)
{
    fraction = std::clamp(fraction, 0.0, 1.0);
    static constexpr const char* partial[] = { "", "▏", "▎", "▍", "▌", "▋", "▊", "▉" };

    const double cells = fraction * width;
    const int full = static_cast<int>(cells);
    const int part = static_cast<int>((cells - full) * 8);

    std::string out;
    for (int i = 0; i < full; i++) {
        out += "█";
    }

    int used = full;
    if (full < width && part > 0) {
        out += partial[part];
        used++;
    }

    for (int i = used; i < width; i++) {
        out += "·";
    }

    return out;
}

/* values are scaled between their min and max - the shape of the curve is what matters */
inline std::string sparkline(const std::deque<double>& values)
{
    static constexpr const char* levels[] = { "▁", "▂", "▃", "▄", "▅", "▆", "▇", "█" };
    if (values.empty()) {
        return "";
    }

    /* the first epochs are far above the rest and would flatten the curve - they're left out of
     * the scale (and drawn clipped) so the trend of the later epochs stays visible */
    const size_t skip = values.size() > 8 ? std::min<size_t>(3, values.size() / 4) : 0;
    const auto [lo, hi] = std::minmax_element(values.begin() + static_cast<long>(skip), values.end());
    std::string out;
    for (const double v : values) {
        const double t = *hi > *lo ? std::clamp((v - *lo) / (*hi - *lo), 0.0, 1.0) : 0.0;
        out += levels[static_cast<int>(t * 7.0 + 0.5)];
    }

    return out;
}

}

struct DashboardOptions {
    std::string title = "mtune";
    size_t rows = 6; /* rows in each parameter table */
    size_t history = 60; /* points in the sparklines */
    bool plain = false; /* force plain output (one line per epoch) */
};

class Dashboard : public Observer {
public:
    explicit Dashboard(DashboardOptions options = {})
        : m_options(std::move(options))
        , m_live(!m_options.plain && isatty(fileno(stdout)))
    {
    }

    void onMessage(const std::string& message) override
    {
        m_status = message;
        if (m_live && m_started) {
            redraw();
        } else {
            std::printf("%s\n", message.c_str());
            std::fflush(stdout);
        }
    }

    void onStart(const StartReport& report) override
    {
        const auto& c = report.config;
        const auto& s = c.schedule;
        m_layout = &report.layout;
        m_epochs = c.epochs;
        m_trainingPositions = report.trainingPositions;
        m_engineLoss = report.staticEvalLoss;
        m_status.clear();

        std::string schedule;
        switch (s.type) {
        case ScheduleType::Constant:
            schedule = "constant";
            break;
        case ScheduleType::Step:
            schedule = std::format("x{:.2f} every {} epochs", s.dropRate, s.dropEvery);
            break;
        case ScheduleType::Cosine:
            schedule = std::format("cosine to x{:.2f}", s.minFactor);
            break;
        }

        if (s.warmupEpochs > 0) {
            schedule += std::format(", {} warmup epochs", s.warmupEpochs);
        }

        m_header = {
            std::format("data    {} train | {} validation | {} terms in {} tables (mg + eg) | {} threads",
                detail::formatCount(static_cast<double>(report.trainingPositions)),
                detail::formatCount(static_cast<double>(report.validationPositions)),
                report.layout.parameters(), report.layout.tables.size(), threadCount()),
            std::format("model   K {:.3f} (fitted {:.3f}) | loss {} | target {} | init {}",
                report.K, report.fittedK, toString(c.loss),
                report.blendsScores ? std::format("{:.2f} result + {:.2f} score", c.lambda, 1.0 - c.lambda) : std::string("result"),
                c.init == Init::Zero ? "zero" : "current"),
            std::format("optim   {} lr {:.3f} ({}) | batch {} ({} steps per epoch)",
                toString(c.optimizer.type), s.learningRate, schedule,
                c.batchSize == 0 ? std::string("full") : std::to_string(c.batchSize), report.batches),
            std::format("traces  linear vs static eval: avg deviation {:.3f} | max {:.3f}{}",
                report.traceCheck.averageDeviation, report.traceCheck.maxDeviation,
                report.traceCheck.averageDeviation < 2.0 ? "  ok" : "  CHECK THE TRACES"),
        };

        m_started = true;
        if (m_live) {
            std::printf("\x1b[?25l"); /* hide cursor */
            redraw();
        } else {
            std::printf("\n%s\n", m_options.title.c_str());
            for (const auto& line : m_header) {
                std::printf("  %s\n", line.c_str());
            }
            std::printf("  engine's own eval on validation: %.8f\n\n", m_engineLoss);
            std::fflush(stdout);
        }
    }

    void onBatch(const BatchReport& report) override
    {
        m_batch = report;
        if (m_live) {
            redraw();
        }
    }

    void onEpoch(const EpochReport& report, const Parameters& params) override
    {
        if (!m_previous.empty()) {
            m_movers.clear();
            for (size_t i = 0; i < params.size(); i++) {
                m_movers.emplace_back(params[i] - m_previous[i], i);
            }

            const size_t n = std::min(m_options.rows, m_movers.size());
            std::partial_sort(m_movers.begin(), m_movers.begin() + n, m_movers.end(),
                [](const auto& a, const auto& b) { return std::abs(a.first) > std::abs(b.first); });
            m_movers.resize(n);
        }

        m_previous = params;
        m_epoch = report;
        m_hasEpoch = true;
        m_batch.reset();

        push(m_trainHistory, report.trainLoss);
        push(m_validationHistory, report.validationLoss);
        push(m_stepHistory, report.stepSize);

        if (m_live) {
            redraw();
        } else {
            std::printf("epoch %zu/%zu | lr %.4f | train %.8f | val %.8f | best %.8f (%zu) | step %.4f | %s pos/s | elapsed %s | eta %s\n",
                report.epoch, m_epochs, report.learningRate, report.trainLoss, report.validationLoss, report.bestValidationLoss,
                report.bestEpoch, report.stepSize, detail::formatCount(report.positionsPerSecond).c_str(),
                detail::formatDuration(report.elapsed.count()).c_str(), detail::formatDuration(report.eta.count()).c_str());
            std::fflush(stdout);
        }
    }

    void onCheckpoint(const Result& result) override
    {
        m_checkpoint = result;
        if (m_live) {
            redraw();
        } else {
            std::printf("checkpoint: best epoch %zu | train %.8f | val %.8f | val rounded %.8f\n",
                result.epoch, result.trainLoss, result.validationLoss, result.roundedValidationLoss);
            std::fflush(stdout);
        }
    }

    void onFinish(const Result& result) override
    {
        m_checkpoint = result;
        m_status = "done";
        if (m_live) {
            redraw();
            std::printf("\x1b[?25h"); /* show cursor */
        }

        std::printf("\nbest epoch %zu: train %.8f | val %.8f | val (rounded) %.8f | engine %.8f | val mse vs results %.8f\n",
            result.epoch, result.trainLoss, result.validationLoss, result.roundedValidationLoss, m_engineLoss, result.validationMse);
        std::fflush(stdout);
    }

    ~Dashboard() override
    {
        if (m_live) {
            std::printf("\x1b[?25h");
        }
    }

private:
    static constexpr const char* bold = "\x1b[1m";
    static constexpr const char* dim = "\x1b[2m";
    static constexpr const char* cyan = "\x1b[36m";
    static constexpr const char* green = "\x1b[32m";
    static constexpr const char* yellow = "\x1b[33m";
    static constexpr const char* reset = "\x1b[0m";

    void push(std::deque<double>& history, double value) const
    {
        history.push_back(value);
        if (history.size() > m_options.history) {
            history.pop_front();
        }
    }

    std::string parameterLabel(size_t index) const
    {
        const size_t P = m_layout->parameters();
        return std::format("{} {}", m_layout->parameterName(index % P), index < P ? "mg" : "eg");
    }

    std::vector<std::string> parameterTables() const
    {
        std::vector<std::string> left;
        std::vector<std::string> right;

        left.push_back(std::format("{}biggest moves last epoch{}", bold, reset));
        for (const auto& [delta, index] : m_movers) {
            left.push_back(std::format("{:<32} {:>+8.2f} -> {:>8.2f}", parameterLabel(index), delta, m_previous[index]));
        }

        if (m_checkpoint.has_value() && !m_checkpoint->statistics.standardError.empty()) {
            const auto& r = *m_checkpoint;
            const size_t P = m_layout->parameters();

            /* least certain: lowest |value| / se among the parameters that are used often enough to matter
             * rarely used parameters are always uncertain - they're only counted */
            const uint64_t minCoverage = std::max<uint64_t>(100, m_trainingPositions / 1000);
            std::vector<std::pair<double, size_t>> uncertain;
            size_t rare = 0;
            for (size_t i = 0; i < r.params.size(); i++) {
                const double se = r.statistics.standardError[i];
                if (r.statistics.coverage[i % P] < minCoverage) {
                    rare += i < P;
                } else if (std::isfinite(se) && se > 0.0) {
                    uncertain.emplace_back(std::abs(r.params[i]) / se, i);
                }
            }

            const size_t n = std::min(m_options.rows, uncertain.size());
            std::partial_sort(uncertain.begin(), uncertain.begin() + n, uncertain.end());

            right.push_back(std::format("{}least certain (epoch {}){}  {}value ± se, t = |value|/se{}", bold, r.epoch, reset, dim, reset));
            for (size_t k = 0; k < n; k++) {
                const auto [t, i] = uncertain[k];
                const double se = r.statistics.standardError[i];
                right.push_back(std::format("{:<32} {:>7.1f} ± {:<6} {}t {:>4.1f}{}", parameterLabel(i), r.params[i],
                    se >= 1000.0 ? std::string(">999") : std::format("{:.1f}", se), t < 2.0 ? yellow : "", t, reset));
            }

            right.push_back(std::format("{}{} terms used in < {} positions are left out{}", dim, rare, detail::formatCount(static_cast<double>(minCoverage)), reset));
        }

        std::vector<std::string> lines;
        const size_t rows = std::max(left.size(), right.size());
        for (size_t i = 0; i < rows; i++) {
            const std::string l = i < left.size() ? left[i] : "";
            const std::string r = i < right.size() ? right[i] : "";
            lines.push_back(padVisible(l, 54) + "  " + r);
        }

        return lines;
    }

    /* pads to a visible width, ignoring ansi escape codes and counting utf-8 code points */
    static std::string padVisible(const std::string& s, size_t width)
    {
        size_t visible = 0;
        bool escape = false;
        for (const unsigned char c : s) {
            if (escape) {
                escape = c != 'm';
            } else if (c == '\x1b') {
                escape = true;
            } else if ((c & 0xC0) != 0x80) {
                visible++;
            }
        }

        return visible >= width ? s : s + std::string(width - visible, ' ');
    }

    void redraw()
    {
        std::vector<std::string> lines;

        lines.push_back(std::format("{}{}{} {}", bold, cyan, m_options.title, reset)
            + std::format("{}{}{}", dim, std::string(60, '-'), reset));
        for (const auto& h : m_header) {
            lines.push_back(std::format("  {}", h));
        }
        lines.emplace_back();

        const size_t epoch = m_batch ? m_batch->epoch : (m_hasEpoch ? m_epoch.epoch : 0);
        const double epochFraction = m_batch
            ? (static_cast<double>(m_batch->epoch - 1) + static_cast<double>(m_batch->batch) / static_cast<double>(m_batch->batches)) / static_cast<double>(m_epochs)
            : static_cast<double>(epoch) / static_cast<double>(std::max<size_t>(m_epochs, 1));

        lines.push_back(std::format("  epoch {:>4}/{:<4} {}{}{} {:>5.1f}%", epoch, m_epochs, green, detail::bar(epochFraction, 40), reset, epochFraction * 100.0));

        if (m_batch) {
            lines.push_back(std::format("  batch {:>4}/{:<4} {} | running loss {:.8f} | lr {:.4f}",
                m_batch->batch, m_batch->batches, detail::bar(static_cast<double>(m_batch->batch) / static_cast<double>(m_batch->batches), 20),
                m_batch->runningLoss, m_batch->learningRate));
        } else {
            lines.emplace_back();
        }

        if (m_hasEpoch) {
            const auto& e = m_epoch;
            lines.push_back(std::format("  elapsed {} | eta {} | {} positions/s | lr {:.4f} | |grad| {:.2e}",
                detail::formatDuration(e.elapsed.count()), detail::formatDuration(e.eta.count()),
                detail::formatCount(e.positionsPerSecond), e.learningRate, e.gradientNorm));
            lines.emplace_back();

            const bool overfitting = e.epoch > e.bestEpoch + 2;
            lines.push_back(std::format("  {}{:<12}{:>14}{:>14}{:>18}{}", dim, "loss", "now", "best", "engine eval", reset));
            lines.push_back(std::format("  {:<12}{:>14.8f}", "train", e.trainLoss));
            lines.push_back(std::format("  {:<12}{}{:>14.8f}{}{:>14.8f}{:>18.8f}  {}best epoch {}{}", "validation",
                overfitting ? yellow : "", e.validationLoss, reset, e.bestValidationLoss, m_engineLoss,
                dim, e.bestEpoch, reset));
            if (m_checkpoint) {
                lines.push_back(std::format("  {:<12}{:>14}{:>14.8f}  {}validation loss with integer parameters{}",
                    "rounded", "", m_checkpoint->roundedValidationLoss, dim, reset));
            }
            lines.emplace_back();

            lines.push_back(std::format("  {:<12}{}{}{}  {:.8f}", "train", cyan, detail::sparkline(m_trainHistory), reset, e.trainLoss));
            lines.push_back(std::format("  {:<12}{}{}{}  {:.8f}", "validation", overfitting ? yellow : green, detail::sparkline(m_validationHistory), reset, e.validationLoss));
            lines.push_back(std::format("  {:<12}{}{}{}  {:.4f} per parameter", "step size", dim, detail::sparkline(m_stepHistory), reset, e.stepSize));
            lines.emplace_back();

            for (auto& l : parameterTables()) {
                lines.push_back("  " + l);
            }
        }

        if (!m_status.empty()) {
            lines.emplace_back();
            lines.push_back(std::format("  {}{}{}", dim, m_status, reset));
        }

        std::string out;
        if (m_drawnLines > 0) {
            out += std::format("\x1b[{}F", m_drawnLines); /* back to the first line of the previous frame */
        }

        for (const auto& line : lines) {
            out += line;
            out += "\x1b[K\n";
        }

        out += "\x1b[J"; /* clear anything left from a taller frame */
        std::fwrite(out.data(), 1, out.size(), stdout);
        std::fflush(stdout);
        m_drawnLines = lines.size();
    }

    DashboardOptions m_options;
    bool m_live;
    bool m_started {};
    const Layout* m_layout {};
    size_t m_epochs {};
    uint64_t m_trainingPositions {};
    double m_engineLoss {};
    std::vector<std::string> m_header;
    std::string m_status;

    std::optional<BatchReport> m_batch;
    EpochReport m_epoch {};
    bool m_hasEpoch {};
    std::optional<Result> m_checkpoint;

    Parameters m_previous;
    std::vector<std::pair<double, size_t>> m_movers;
    std::deque<double> m_trainHistory;
    std::deque<double> m_validationHistory;
    std::deque<double> m_stepHistory;
    size_t m_drawnLines {};
};

/* appends one json object per line - easy to plot with pandas / jq or to feed another dashboard */
class JsonlLogger : public Observer {
public:
    explicit JsonlLogger(const std::string& path)
        : m_file(std::fopen(path.c_str(), "w"))
    {
    }

    ~JsonlLogger() override
    {
        if (m_file) {
            std::fclose(m_file);
        }
    }

    void onStart(const StartReport& r) override
    {
        write(std::format(R"({{"event":"start","train":{},"validation":{},"parameters":{},"K":{},"fitted_K":{},"engine_loss":{},"trace_avg_deviation":{},"trace_max_deviation":{}}})",
            r.trainingPositions, r.validationPositions, r.layout.parameters(), r.K, r.fittedK, r.staticEvalLoss,
            r.traceCheck.averageDeviation, r.traceCheck.maxDeviation));
    }

    void onEpoch(const EpochReport& e, const Parameters&) override
    {
        write(std::format(R"({{"event":"epoch","epoch":{},"lr":{},"train":{},"validation":{},"best":{},"best_epoch":{},"grad_norm":{},"step":{},"pos_per_s":{},"elapsed":{}}})",
            e.epoch, e.learningRate, e.trainLoss, e.validationLoss, e.bestValidationLoss, e.bestEpoch, e.gradientNorm,
            e.stepSize, e.positionsPerSecond, e.elapsed.count()));
    }

    void onCheckpoint(const Result& r) override
    {
        write(std::format(R"({{"event":"checkpoint","epoch":{},"train":{},"validation":{},"validation_rounded":{}}})",
            r.epoch, r.trainLoss, r.validationLoss, r.roundedValidationLoss));
    }

private:
    void write(const std::string& line)
    {
        if (m_file) {
            std::fprintf(m_file, "%s\n", line.c_str());
            std::fflush(m_file);
        }
    }

    std::FILE* m_file;
};

class Observers : public Observer {
public:
    explicit Observers(std::vector<Observer*> observers)
        : m_observers(std::move(observers))
    {
    }

    void onStart(const StartReport& r) override
    {
        for (auto* o : m_observers)
            o->onStart(r);
    }

    void onBatch(const BatchReport& r) override
    {
        for (auto* o : m_observers)
            o->onBatch(r);
    }

    void onEpoch(const EpochReport& r, const Parameters& p) override
    {
        for (auto* o : m_observers)
            o->onEpoch(r, p);
    }

    void onCheckpoint(const Result& r) override
    {
        for (auto* o : m_observers)
            o->onCheckpoint(r);
    }

    void onFinish(const Result& r) override
    {
        for (auto* o : m_observers)
            o->onFinish(r);
    }

    void onMessage(const std::string& m) override
    {
        for (auto* o : m_observers)
            o->onMessage(m);
    }

private:
    std::vector<Observer*> m_observers;
};

}
