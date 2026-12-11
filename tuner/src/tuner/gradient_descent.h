#pragma once

#include "tuner/file_generation.h"
#include "tuner/training_data.h"
#include "tuner/tuning_parameters.h"

#include <fmt/chrono.h>

#include <cmath>

namespace tuner {

double sigmoid(double K, double E)
{
    return 1.0 / (1.0 + exp(-K * E / 400.0));
}

/* king danger of a single king (mg and eg) - summed from the safety inputs of that king */
struct KingDanger {
    double mg;
    double eg;
};

static KingDanger computeKingDanger(const Terms& safety, const GradientArray& params)
{
    KingDanger danger { 0.0, 0.0 };
    for (const auto& term : safety) {
        danger.mg += term.weight * params[GamePhaseMg][term.index];
        danger.eg += term.weight * params[GamePhaseEg][term.index];
    }

    /* mirror the cap of the static evaluation */
    danger.mg = std::clamp(danger.mg, 0.0, static_cast<double>(evaluation::s_maxKingDanger));
    danger.eg = std::max(danger.eg, 0.0);

    return danger;
}

/* sign of each king's safety score from white's perspective */
constexpr std::array<double, 2> s_safetySigns { 1.0, -1.0 };

/* the mg and eg scores of a position before the phase factors are applied */
struct EvalParts {
    double mg;
    double eg; /* eg score before the complexity adjustment */
    double complexity;
    std::array<KingDanger, 2> dangers;
};

static EvalParts computeEvalParts(const TrainingData& data, const GradientArray& params)
{
    EvalParts parts {};

    for (const auto& term : data.terms) {
        parts.mg += term.weight * params[GamePhaseMg][term.index];
        parts.eg += term.weight * params[GamePhaseEg][term.index];
    }

    /* king safety: -danger^2 / 720 (mg) and -danger / 20 (eg) for each king */
    for (size_t side = 0; side < data.safety.size(); side++) {
        parts.dangers[side] = computeKingDanger(data.safety[side], params);
        parts.mg -= s_safetySigns[side] * parts.dangers[side].mg * parts.dangers[side].mg / 720.0;
        parts.eg -= s_safetySigns[side] * parts.dangers[side].eg / 20.0;
    }

    /* complexity only uses the eg values */
    for (const auto& term : data.complexity) {
        parts.complexity += term.weight * params[GamePhaseEg][term.index];
    }

    return parts;
}

static double sign(double value)
{
    return (value > 0.0) - (value < 0.0);
}

/* complexity adjustment: sign(eg) * max(complexity, -|eg|) */
static double complexityAdjustment(const EvalParts& parts)
{
    return sign(parts.eg) * std::max(parts.complexity, -std::abs(parts.eg));
}

double linearEvaluation(const TrainingData& data, const GradientArray& params)
{
    const auto parts = computeEvalParts(data, params);
    const double eg = parts.eg + complexityAdjustment(parts);

    return parts.mg * data.pFactors[GamePhaseMg] + eg * data.pFactors[GamePhaseEg];
}

static void updateSingleGradient(const TrainingData& data, GradientArray& gradient, const GradientArray& params, double K)
{
    const auto parts = computeEvalParts(data, params);
    const double E = parts.mg * data.pFactors[GamePhaseMg]
        + (parts.eg + complexityAdjustment(parts)) * data.pFactors[GamePhaseEg];
    const double S = sigmoid(K, E);
    const double X = (data.result - S) * S * (1 - S);

    /* when the complexity clamps the eg score to 0, the eg score no longer depends on the eg terms
     * otherwise the adjustment only depends on the sign of the eg score (and the complexity terms) */
    const bool complexityClamped = parts.complexity <= -std::abs(parts.eg);

    const double mgBase = X * data.pFactors[GamePhaseMg];
    const double egBase = complexityClamped ? 0.0 : X * data.pFactors[GamePhaseEg];

    for (const auto& term : data.terms) {
        gradient[GamePhaseMg][term.index] += mgBase * term.weight;
        gradient[GamePhaseEg][term.index] += egBase * term.weight;
    }

    /* chain rule through the king safety:
     * d/dw (-danger^2 / 720) = -2 * danger / 720 * x
     * d/dw (-danger / 20)    = -1 / 20 * x (only while the danger is positive) */
    for (size_t side = 0; side < data.safety.size(); side++) {
        const auto& danger = parts.dangers[side];
        const bool mgCapped = danger.mg >= evaluation::s_maxKingDanger;
        const double mgFactor = mgCapped ? 0.0 : -s_safetySigns[side] * 2.0 * danger.mg / 720.0;
        const double egFactor = danger.eg > 0.0 ? -s_safetySigns[side] / 20.0 : 0.0;

        for (const auto& term : data.safety[side]) {
            gradient[GamePhaseMg][term.index] += mgBase * mgFactor * term.weight;
            gradient[GamePhaseEg][term.index] += egBase * egFactor * term.weight;
        }
    }

    /* d/dw sign(eg) * complexity = sign(eg) * x (only while not clamped) */
    const double complexityFactor = sign(parts.eg);
    for (const auto& term : data.complexity) {
        gradient[GamePhaseEg][term.index] += egBase * complexityFactor * term.weight;
    }
}

static void computeGradient(const std::vector<TrainingData>& data, GradientArray& gradient, const GradientArray& params, double K)
{
    // clang-format off
    #pragma omp parallel shared(gradient)
    {
        GradientArray local = {};

        #pragma omp for schedule(static)
        for (const auto& d : data) {
            updateSingleGradient(d, local, params, K);
        }

        #pragma omp critical
        for (size_t i = 0; i < s_nTerms; i++) {
            gradient[GamePhaseMg][i] += local[GamePhaseMg][i];
            gradient[GamePhaseEg][i] += local[GamePhaseEg][i];
        }
    }
    // clang-format on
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

/* all terms start from 0 except for the king safety terms
 * the king danger is applied non-linearly and the gradient of danger^2 is 0 when there's no danger
 * so the safety terms start from the current values to get the tuning going */
static GradientArray initialParameters()
{
    GradientArray params {};
    const auto* terms = reinterpret_cast<const evaluation::TermScore*>(&evaluation::s_terms);

    size_t index = 0;
    for (const auto& trace : evaluation::s_traceIterable) {
        for (size_t i = 0; i < trace.traces.size(); i++, index++) {
            if (trace.name.starts_with("safety")) {
                params[GamePhaseMg][index] = terms[index].mg();
                params[GamePhaseEg][index] = terms[index].eg();
            }
        }
    }

    return params;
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

    const auto trainingSet = tuner::unpackTrainingData();
    if (!trainingSet.has_value() || trainingSet->training.empty() || trainingSet->validation.empty()) {
        exit(1);
    }

    const auto& trainingData = trainingSet->training;
    const auto& validationData = trainingSet->validation;

    verifyLinearEvaluation(trainingData);
    const double optimalK = computeOptimalK(trainingData);
    const double K = s_useComputedK ? optimalK : s_kValue;
    fmt::println("Tuning with K: {:.4f}\n", K);

    GradientArray params = initialParameters();
    GradientArray momentum = {};
    GradientArray velocity = {};

    const auto startTime = steady_clock::now();
    const double positions = static_cast<double>(trainingData.size());

    for (size_t epoch = 1; epoch < s_epochs + 1; epoch++) {
        GradientArray gradient {};

        computeGradient(trainingData, gradient, params, K);

        for (size_t i = 0; i < s_nTerms; i++) {
            const double mg_grad = (-K / 200.0) * gradient[GamePhaseMg][i] / positions;
            const double eg_grad = (-K / 200.0) * gradient[GamePhaseEg][i] / positions;

            momentum[GamePhaseMg][i] = s_beta1 * momentum[GamePhaseMg][i] + (1.0 - s_beta1) * mg_grad;
            momentum[GamePhaseEg][i] = s_beta1 * momentum[GamePhaseEg][i] + (1.0 - s_beta1) * eg_grad;

            velocity[GamePhaseMg][i] = s_beta2 * velocity[GamePhaseMg][i] + (1.0 - s_beta2) * pow(mg_grad, 2);
            velocity[GamePhaseEg][i] = s_beta2 * velocity[GamePhaseEg][i] + (1.0 - s_beta2) * pow(eg_grad, 2);

            params[GamePhaseMg][i] -= s_learningRate * momentum[GamePhaseMg][i] / (1e-8 + sqrt(velocity[GamePhaseMg][i]));
            params[GamePhaseEg][i] -= s_learningRate * momentum[GamePhaseEg][i] / (1e-8 + sqrt(velocity[GamePhaseEg][i]));
        }

        const double trainingError = tunedEvaluationError(trainingData, params, K);
        const double validationError = tunedEvaluationError(validationData, params, K);

        const duration<double> timeSpent = steady_clock::now() - startTime;
        const auto timeLeft = estimateTimeLeft(timeSpent, epoch);
        const double progress = 100.0 / s_epochs * epoch;

        fmt::println("Epoch: {} [{:.2f}%] | err: {:.8f} | val err: {:.8f} | elapsed: {:%M:%S} | eta: {:%M:%S}",
            epoch, progress, trainingError, validationError, duration_cast<seconds>(timeSpent), timeLeft);

        if (epoch % s_parameterPrintRate == 0) {
            prettyPrintToFile(params, epoch, K, trainingError, validationError);
        }
    }
}
}
