#pragma once

#include "tuner/file_generation.h"
#include "tuner/training_data.h"
#include "tuner/tuning_parameters.h"

#include <fmt/chrono.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <span>

namespace tuner {

double sigmoid(double K, double E)
{
    return 1.0 / (1.0 + exp(-K * E / 400.0));
}

double linearEvaluation(const TrainingData& data, const GradientArray& params)
{
    double mgScore = 0.0;
    double egScore = 0.0;

    for (const auto& term : data.terms) {
        mgScore += term.weight * params[GamePhaseMg][term.index];
        egScore += term.weight * params[GamePhaseEg][term.index];
    }

    return mgScore * data.pFactors[GamePhaseMg] + egScore * data.pFactors[GamePhaseEg];
}

/* adds the gradient of a single position and returns its squared error */
static double updateSingleGradient(const TrainingData& data, GradientArray& gradient, const GradientArray& params, double K)
{
    const double E = linearEvaluation(data, params);
    const double S = sigmoid(K, E);
    const double X = (data.result - S) * S * (1 - S);

    const double mgBase = X * data.pFactors[GamePhaseMg];
    const double egBase = X * data.pFactors[GamePhaseEg];

    for (const auto& term : data.terms) {
        gradient[GamePhaseMg][term.index] += mgBase * term.weight;
        gradient[GamePhaseEg][term.index] += egBase * term.weight;
    }

    return (data.result - S) * (data.result - S);
}

/* computes the gradient of the given batch and returns the sum of its squared errors
 * NOTE: the errors are computed with the parameters before the step - ie. it's the error the batch "sees" */
static double computeGradient(std::span<const TrainingData> batch, GradientArray& gradient, const GradientArray& params, double K)
{
    double totalError = 0.0;

    // clang-format off
    #pragma omp parallel shared(gradient) reduction(+ : totalError)
    {
        GradientArray local = {};

        #pragma omp for schedule(static)
        for (const auto& d : batch) {
            totalError += updateSingleGradient(d, local, params, K);
        }

        #pragma omp critical
        for (size_t i = 0; i < s_nTerms; i++) {
            gradient[GamePhaseMg][i] += local[GamePhaseMg][i];
            gradient[GamePhaseEg][i] += local[GamePhaseEg][i];
        }
    }
    // clang-format on

    return totalError;
}

/* the state of the optimizer - kept together so it can be stepped from anywhere (and later saved / resumed) */
struct AdamState {
    GradientArray params {};
    GradientArray momentum {};
    GradientArray velocity {};
};

/* one Adam step with the gradient of a batch of the given size */
static void adamStep(AdamState& state, const GradientArray& gradient, double batchSize, double K, double learningRate)
{
    for (size_t phase = 0; phase < s_gamePhases; phase++) {
        for (size_t i = 0; i < s_nTerms; i++) {
            const double grad = (-K / 200.0) * gradient[phase][i] / batchSize;

            state.momentum[phase][i] = s_beta1 * state.momentum[phase][i] + (1.0 - s_beta1) * grad;
            state.velocity[phase][i] = s_beta2 * state.velocity[phase][i] + (1.0 - s_beta2) * grad * grad;

            state.params[phase][i] -= learningRate * state.momentum[phase][i] / (1e-8 + sqrt(state.velocity[phase][i]));
        }
    }
}

/* splits the training data into batches of s_batchSize (the last one might be smaller)
 * s_batchSize == 0 gives a single batch with all positions (full batch) */
static std::vector<std::span<const TrainingData>> createBatches(const std::vector<TrainingData>& data)
{
    const size_t batchSize = s_batchSize == 0 ? data.size() : s_batchSize;

    std::vector<std::span<const TrainingData>> batches;
    for (size_t start = 0; start < data.size(); start += batchSize) {
        batches.emplace_back(data.data() + start, std::min(batchSize, data.size() - start));
    }

    return batches;
}

static double tunedEvaluationError(const std::vector<TrainingData>& data, const GradientArray& params, double K)
{
    double total = 0.0;

    // clang-format off
    #pragma omp parallel for schedule(static) reduction(+ : total)
    for (const auto& d : data) {
        total += pow(d.result - sigmoid(K, linearEvaluation(d, params)), 2);
    }
    // clang-format on

    return total / static_cast<double>(data.size());
}

static double staticEvaluationError(const std::vector<TrainingData>& data, double K)
{
    double total = 0.0;

    // clang-format off
    #pragma omp parallel for schedule(static) reduction(+ : total)
    for (const auto& d : data) {
        total += pow(d.result - sigmoid(K, d.staticEval), 2);
    }
    // clang-format on

    return total / static_cast<double>(data.size());
}

/* find the K that minimizes the error of the current static evaluation
 * refines the search with smaller and smaller steps around the best K found so far */
static double computeOptimalK(const std::vector<TrainingData>& data)
{
    constexpr double rate = 10.0;
    constexpr int iterations = 4;

    double start = 0.0;
    double end = 10.0;
    double step = 1.0;
    double best = staticEvaluationError(data, start);
    double bestK = start;

    for (int i = 0; i < iterations; i++) {
        for (double k = start; k <= end; k += step) {
            const double error = staticEvaluationError(data, k);
            if (error <= best) {
                best = error;
                bestK = k;
            }
        }

        start = std::max(bestK - step, 0.0);
        end = bestK + step;
        step /= rate;
    }

    fmt::println("Optimal K for the current evaluation: {:.4f} (error: {:.8f})", bestK, best);
    return bestK;
}

static std::chrono::seconds estimateTimeLeft(const std::chrono::duration<double> timeSpent, size_t epoch)
{
    using namespace std::chrono;

    const auto timeSpentEachEpoch = timeSpent / epoch;
    return duration_cast<seconds>((s_epochs - epoch) * timeSpentEachEpoch);
}

/* sanity check of the tracing: with the current terms as parameters the linear evaluation
 * should reproduce the static evaluation (apart from integer rounding in the engine)
 * a large deviation means that a term is not traced correctly or that the scaling differs */
static void verifyLinearEvaluation(const std::vector<TrainingData>& data)
{
    GradientArray current {};
    const auto* terms = reinterpret_cast<const evaluation::TermScore*>(&evaluation::s_terms);
    for (size_t i = 0; i < s_nTerms; i++) {
        current[GamePhaseMg][i] = terms[i].mg();
        current[GamePhaseEg][i] = terms[i].eg();
    }

    double totalDeviation = 0.0;
    double maxDeviation = 0.0;

    // clang-format off
    #pragma omp parallel for schedule(static) reduction(+ : totalDeviation) reduction(max : maxDeviation)
    for (const auto& d : data) {
        const double deviation = std::abs(linearEvaluation(d, current) - d.staticEval);
        totalDeviation += deviation;
        maxDeviation = std::max(maxDeviation, deviation);
    }
    // clang-format on

    fmt::println("Linear evaluation vs static evaluation: avg deviation {:.3f} | max deviation {:.3f}",
        totalDeviation / static_cast<double>(data.size()), maxDeviation);
}

static void runGradientDescentTuning()
{
    using namespace std::chrono;

    auto trainingSet = tuner::unpackTrainingData();
    if (!trainingSet.has_value() || trainingSet->training.empty() || trainingSet->validation.empty()) {
        exit(1);
    }

    auto& trainingData = trainingSet->training;
    const auto& validationData = trainingSet->validation;

    verifyLinearEvaluation(trainingData);
    const double optimalK = computeOptimalK(trainingData);
    const double K = s_useComputedK ? optimalK : s_kValue;
    fmt::println("Tuning with K: {:.4f}\n", K);

    /* shuffle once so each batch is a random sample - the training data is often sorted by game
     * the batch order is reshuffled every epoch, while each batch stays contiguous in memory */
    std::mt19937_64 rng { s_shuffleSeed };
    std::shuffle(trainingData.begin(), trainingData.end(), rng);
    auto batches = createBatches(trainingData);

    fmt::println("Batches: {} of {} positions\n", batches.size(), batches.front().size());

    AdamState state {};
    const auto startTime = steady_clock::now();

    for (size_t epoch = 1; epoch < s_epochs + 1; epoch++) {
        std::shuffle(batches.begin(), batches.end(), rng);

        const double learningRate = s_learningRate * pow(s_lrStepRate, static_cast<double>((epoch - 1) / s_lrDropRate));

        double runningError = 0.0;
        for (const auto& batch : batches) {
            GradientArray gradient {};
            runningError += computeGradient(batch, gradient, state.params, K);
            adamStep(state, gradient, static_cast<double>(batch.size()), K, learningRate);
        }

        /* training error is the average error over the epoch's batches (free to compute)
         * the exact error with the final parameters is only computed when writing the results */
        const double trainingError = runningError / static_cast<double>(trainingData.size());
        const double validationError = tunedEvaluationError(validationData, state.params, K);

        const duration<double> timeSpent = steady_clock::now() - startTime;
        const auto timeLeft = estimateTimeLeft(timeSpent, epoch);
        const double progress = 100.0 / s_epochs * epoch;

        fmt::println("Epoch: {} [{:.2f}%] | lr: {:.4f} | err: {:.8f} | val err: {:.8f} | elapsed: {:%M:%S} | eta: {:%M:%S}",
            epoch, progress, learningRate, trainingError, validationError, duration_cast<seconds>(timeSpent), timeLeft);

        if (epoch % s_parameterPrintRate == 0 || epoch == s_epochs) {
            const double exactError = tunedEvaluationError(trainingData, state.params, K);
            prettyPrintToFile(state.params, epoch, K, exactError, validationError);
        }
    }
}
}
