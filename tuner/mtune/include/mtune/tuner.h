#pragma once

/*
 * mtune - the tuning loop
 *
 *   mtune::Dataset data = mtune::Dataset::load("traces.mtd");
 *   mtune::Config config;            // defaults are sensible - see the members
 *   mtune::Tuner tuner(std::move(data), config);
 *   mtune::Dashboard dashboard;      // or any other mtune::Observer
 *   const mtune::Result result = tuner.run(dashboard);
 *
 * the data is shuffled once (fixed seed), a part is split off for validation and the rest is
 * trained on with mini-batches. the parameters with the best validation loss are returned.
 */

#include "mtune/model.h"
#include "mtune/optimizer.h"

#include <chrono>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>

namespace mtune {

enum class Init : uint8_t {
    Zero, /* start from scratch - avoids getting stuck around the engine's current values */
    Current, /* start from the engine's current values - fine tuning */
};

struct Config {
    size_t epochs = 100;
    size_t batchSize = 16384; /* 0 = full batch */
    OptimizerConfig optimizer {};
    ScheduleConfig schedule {};
    Loss loss = Loss::Mse;
    Init init = Init::Zero;

    std::optional<double> K {}; /* fixed K - when empty, the K fitted to the engine's static eval is used */
    double lambda = 1.0; /* weight of the game result vs. the search score in the target */

    double validationFraction = 0.1;
    uint64_t seed = 0x6d656c74646f776e;
    int threads = 0; /* 0 = all available */

    size_t patience = 0; /* stop when the validation loss hasn't improved for this many epochs (0 = never) */
    size_t checkpointInterval = 10; /* epochs between checkpoints (stats + onCheckpoint) */
};

/* per parameter statistics - all vectors hold 2 * P values (mg then eg) except coverage (P) */
struct Statistics {
    Parameters standardError;
    std::vector<uint64_t> coverage;
};

struct EpochReport {
    size_t epoch;
    double learningRate;
    double trainLoss; /* running loss over the epoch's batches */
    double validationLoss;
    double bestValidationLoss;
    size_t bestEpoch;
    double gradientNorm; /* of the last batch */
    double stepSize; /* average absolute parameter change during the epoch */
    double positionsPerSecond;
    std::chrono::duration<double> elapsed;
    std::chrono::duration<double> eta;
};

struct BatchReport {
    size_t epoch;
    size_t batch;
    size_t batches;
    double learningRate;
    double runningLoss;
};

struct StartReport {
    const Config& config;
    const Layout& layout;
    size_t trainingPositions;
    size_t validationPositions;
    size_t batches;
    double K;
    double fittedK;
    double staticEvalLoss; /* the engine's own evaluation on the validation data */
    TraceCheck traceCheck;
    bool blendsScores;
};

struct Result {
    Parameters params; /* best validation loss */
    size_t epoch;
    double K;
    double trainLoss;
    double validationLoss;
    double roundedValidationLoss; /* with all parameters rounded to integers, as the engine uses them */
    double validationMse; /* mse against the game results - comparable between losses and lambdas */
    Statistics statistics;
};

/* receives the progress of the tuning - override what you need */
class Observer {
public:
    virtual ~Observer() = default;
    virtual void onStart(const StartReport&) { }
    virtual void onBatch(const BatchReport&) { }
    virtual void onEpoch(const EpochReport&, const Parameters&) { }
    virtual void onCheckpoint(const Result&) { }
    virtual void onFinish(const Result&) { }
    virtual void onMessage(const std::string&) { }
};

class Tuner {
public:
    Tuner(Dataset data, Config config)
        : m_config(config)
        , m_train(std::move(data))
    {
#ifdef _OPENMP
        if (m_config.threads > 0) {
            omp_set_num_threads(m_config.threads);
        }
#endif
    }

    Result run(Observer& observer)
    {
        using namespace std::chrono;

        const size_t P = m_train.parameters();

        observer.onMessage("checking traces..");
        const TraceCheck traceCheck = checkTraces(m_train);

        observer.onMessage("fitting K..");
        const double fittedK = fitK(m_train, m_config.loss);
        const double K = m_config.K.value_or(fittedK);

        observer.onMessage("shuffling and splitting the data..");
        m_train.shuffle(m_config.seed);
        const size_t validationSize = static_cast<size_t>(static_cast<double>(m_train.size()) * m_config.validationFraction);
        m_validation = m_train.splitOff(m_train.size() - validationSize);

        const auto trainTargets = computeTargets(m_train, K, m_config.lambda);
        const auto validationTargets = computeTargets(m_validation, K, m_config.lambda);
        const auto coverage = computeCoverage(m_train);

        const size_t batchSize = m_config.batchSize == 0 ? m_train.size() : std::min(m_config.batchSize, m_train.size());
        std::vector<size_t> batchStarts;
        for (size_t start = 0; start < m_train.size(); start += batchSize) {
            batchStarts.push_back(start);
        }

        observer.onStart({
            .config = m_config,
            .layout = m_train.layout,
            .trainingPositions = m_train.size(),
            .validationPositions = m_validation.size(),
            .batches = batchStarts.size(),
            .K = K,
            .fittedK = fittedK,
            .staticEvalLoss = staticEvalLoss(m_validation, validationTargets, K, m_config.loss),
            .traceCheck = traceCheck,
            .blendsScores = m_config.lambda < 1.0 && m_train.hasScores(),
        });

        Parameters params = m_config.init == Init::Current ? m_train.layout.current : Parameters(2 * P, 0.0);
        Parameters gradient(2 * P, 0.0);
        Parameters previous(2 * P, 0.0);
        Optimizer optimizer(m_config.optimizer, 2 * P);
        GradientComputer computer(P);
        std::mt19937_64 rng { m_config.seed };

        Result best {
            .params = params,
            .epoch = 0,
            .K = K,
            .trainLoss = averageLoss(m_train, trainTargets, params, K, m_config.loss),
            .validationLoss = m_validation.size() > 0 ? averageLoss(m_validation, validationTargets, params, K, m_config.loss) : std::numeric_limits<double>::infinity(),
            .roundedValidationLoss = 0.0,
            .validationMse = 0.0,
            .statistics = {},
        };
        best.statistics.coverage = coverage;

        const auto startTime = steady_clock::now();
        auto lastBatchReport = startTime;
        size_t epochsWithoutImprovement = 0;

        for (size_t epoch = 1; epoch <= m_config.epochs; epoch++) {
            std::shuffle(batchStarts.begin(), batchStarts.end(), rng);
            previous = params;

            double runningLoss = 0.0;
            size_t seen = 0;
            double learningRate = 0.0;

            for (size_t b = 0; b < batchStarts.size(); b++) {
                const size_t first = batchStarts[b];
                const size_t last = std::min(first + batchSize, m_train.size());

                learningRate = learningRateAt(m_config.schedule,
                    static_cast<double>(epoch - 1) + static_cast<double>(b) / static_cast<double>(batchStarts.size()), m_config.epochs);

                runningLoss += computer.compute(m_train, trainTargets, first, last, params, K, m_config.loss, gradient);
                seen += last - first;
                optimizer.step(params, gradient, learningRate);

                const auto now = steady_clock::now();
                if (now - lastBatchReport > milliseconds(100)) {
                    lastBatchReport = now;
                    observer.onBatch({ epoch, b + 1, batchStarts.size(), learningRate, runningLoss / static_cast<double>(seen) });
                }
            }

            const double trainLoss = runningLoss / static_cast<double>(seen);
            /* without a validation set the training loss decides which parameters are the best */
            const double validationLoss = m_validation.size() > 0 ? averageLoss(m_validation, validationTargets, params, K, m_config.loss) : trainLoss;

            if (validationLoss < best.validationLoss) {
                best.params = params;
                best.epoch = epoch;
                best.validationLoss = validationLoss;
                best.trainLoss = trainLoss;
                epochsWithoutImprovement = 0;
            } else {
                epochsWithoutImprovement++;
            }

            double gradientNorm = 0.0;
            double stepSize = 0.0;
            for (size_t i = 0; i < 2 * P; i++) {
                gradientNorm += gradient[i] * gradient[i];
                stepSize += std::abs(params[i] - previous[i]);
            }

            const duration<double> elapsed = steady_clock::now() - startTime;
            const double positionsPerSecond = static_cast<double>(epoch * m_train.size()) / elapsed.count();

            observer.onEpoch({
                                 .epoch = epoch,
                                 .learningRate = learningRate,
                                 .trainLoss = trainLoss,
                                 .validationLoss = validationLoss,
                                 .bestValidationLoss = best.validationLoss,
                                 .bestEpoch = best.epoch,
                                 .gradientNorm = std::sqrt(gradientNorm),
                                 .stepSize = stepSize / static_cast<double>(2 * P),
                                 .positionsPerSecond = positionsPerSecond,
                                 .elapsed = elapsed,
                                 .eta = elapsed / static_cast<double>(epoch) * static_cast<double>(m_config.epochs - epoch),
                             },
                params);

            const bool stop = m_config.patience > 0 && epochsWithoutImprovement >= m_config.patience;
            const bool last = epoch == m_config.epochs || stop;

            if (last || (m_config.checkpointInterval > 0 && epoch % m_config.checkpointInterval == 0)) {
                finalize(best, trainTargets, validationTargets);
                observer.onCheckpoint(best);
            }

            if (stop) {
                observer.onMessage("validation loss stopped improving - stopping early");
                break;
            }
        }

        observer.onFinish(best);
        return best;
    }

    const Dataset& trainingData() const
    {
        return m_train;
    }

    const Dataset& validationData() const
    {
        return m_validation;
    }

private:
    void finalize(Result& result, std::span<const float> trainTargets, std::span<const float> validationTargets) const
    {
        result.trainLoss = averageLoss(m_train, trainTargets, result.params, result.K, m_config.loss);

        Parameters rounded = result.params;
        for (auto& v : rounded) {
            v = std::round(v);
        }

        result.roundedValidationLoss = averageLoss(m_validation, validationTargets, rounded, result.K, m_config.loss);
        result.statistics.standardError = standardErrors(m_train, trainTargets, result.params, result.K);

        const auto results = computeTargets(m_validation, result.K, 1.0);
        result.validationMse = averageLoss(m_validation, results, result.params, result.K, Loss::Mse);
    }

    Config m_config;
    Dataset m_train;
    Dataset m_validation;
};

}
