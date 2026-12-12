#pragma once

/*
 * mtune - the linear model
 *
 * the evaluation of a position is reproduced as
 *
 *   E = mgFactor * sum(w * mg[i]) + egFactor * sum(w * eg[i]) + offset
 *
 * and mapped to an expected result with S = sigmoid(K * E / 400).
 *
 * the target of a position is a blend of the game result and the search score (if the data has one):
 *
 *   target = lambda * result + (1 - lambda) * sigmoid(K * score / 400)
 *
 * two losses are supported:
 *   mse: (target - S)^2                                  - the classic texel tuning loss
 *   bce: -(target * log(S) + (1 - target) * log(1 - S))  - cross entropy, steeper gradients far from the target
 */

#include "mtune/dataset.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

#ifdef _OPENMP
#include <omp.h>
#endif

namespace mtune {

enum class Loss : uint8_t {
    Mse,
    Bce,
};

using Parameters = std::vector<double>; /* mg[0..P) followed by eg[0..P) */

inline double sigmoid(double K, double E)
{
    return 1.0 / (1.0 + std::exp(-K * E / 400.0));
}

inline int threadCount()
{
#ifdef _OPENMP
    return omp_get_max_threads();
#else
    return 1;
#endif
}

inline int threadIndex()
{
#ifdef _OPENMP
    return omp_get_thread_num();
#else
    return 0;
#endif
}

inline double linearEvaluation(const Dataset& data, size_t i, const Parameters& params)
{
    const size_t P = data.parameters();
    double mg = 0.0;
    double eg = 0.0;

    for (const auto& c : data.coefficientsOf(i)) {
        mg += c.weight * params[c.index];
        eg += c.weight * params[P + c.index];
    }

    return mg * data.mgFactor[i] + eg * data.egFactor[i] + data.offset[i];
}

inline double lossOf(Loss loss, double target, double S)
{
    if (loss == Loss::Mse) {
        return (target - S) * (target - S);
    }

    constexpr double eps = 1e-12;
    return -(target * std::log(std::max(S, eps)) + (1.0 - target) * std::log(std::max(1.0 - S, eps)));
}

/* d(loss) / dE */
inline double lossDerivative(Loss loss, double K, double target, double S)
{
    if (loss == Loss::Mse) {
        return -2.0 * (target - S) * S * (1.0 - S) * K / 400.0;
    }

    return (S - target) * K / 400.0;
}

/* the targets depend on K (when blending with scores), so they're computed once K is known */
inline std::vector<float> computeTargets(const Dataset& data, double K, double lambda)
{
    std::vector<float> targets(data.size());
    const bool blend = lambda < 1.0 && data.hasScores();

    for (size_t i = 0; i < data.size(); i++) {
        double target = data.result[i];
        if (blend && !std::isnan(data.score[i])) {
            target = lambda * data.result[i] + (1.0 - lambda) * sigmoid(K, data.score[i]);
        }

        targets[i] = static_cast<float>(target);
    }

    return targets;
}

/* the average loss of the given parameters over the whole data set */
inline double averageLoss(const Dataset& data, std::span<const float> targets, const Parameters& params, double K, Loss loss)
{
    double total = 0.0;

    // clang-format off
    #pragma omp parallel for schedule(static) reduction(+ : total)
    for (size_t i = 0; i < data.size(); i++) {
        total += lossOf(loss, targets[i], sigmoid(K, linearEvaluation(data, i, params)));
    }
    // clang-format on

    return data.size() == 0 ? 0.0 : total / static_cast<double>(data.size());
}

/* the average loss of the engine's own static evaluation */
inline double staticEvalLoss(const Dataset& data, std::span<const float> targets, double K, Loss loss)
{
    double total = 0.0;

    // clang-format off
    #pragma omp parallel for schedule(static) reduction(+ : total)
    for (size_t i = 0; i < data.size(); i++) {
        total += lossOf(loss, targets[i], sigmoid(K, data.staticEval[i]));
    }
    // clang-format on

    return data.size() == 0 ? 0.0 : total / static_cast<double>(data.size());
}

/*
 * the K that best maps the engine's static evaluation to the game results
 * the loss is unimodal in K, so a golden section search converges quickly and precisely
 */
inline double fitK(const Dataset& data, Loss loss, double low = 0.01, double high = 20.0)
{
    const auto results = computeTargets(data, 1.0, 1.0);
    const auto f = [&](double K) { return staticEvalLoss(data, results, K, loss); };

    const double phi = (std::sqrt(5.0) - 1.0) / 2.0;
    double a = low;
    double b = high;
    double c = b - phi * (b - a);
    double d = a + phi * (b - a);
    double fc = f(c);
    double fd = f(d);

    while (b - a > 1e-5) {
        if (fc < fd) {
            b = d;
            d = c;
            fd = fc;
            c = b - phi * (b - a);
            fc = f(c);
        } else {
            a = c;
            c = d;
            fc = fd;
            d = a + phi * (b - a);
            fd = f(d);
        }
    }

    return (a + b) / 2.0;
}

/* computes the average gradient of the loss over a range of positions
 * keeps per thread buffers, so no allocations happen while tuning */
class GradientComputer {
public:
    explicit GradientComputer(size_t parameters)
        : m_size(2 * parameters)
        , m_local(static_cast<size_t>(threadCount()), Parameters(2 * parameters))
    {
    }

    /* returns the summed loss of the range (computed with the parameters before the step) */
    double compute(const Dataset& data, std::span<const float> targets, size_t first, size_t last,
        const Parameters& params, double K, Loss loss, Parameters& gradient)
    {
        const size_t P = data.parameters();
        double totalLoss = 0.0;

        // clang-format off
        #pragma omp parallel reduction(+ : totalLoss)
        {
            auto& local = m_local[static_cast<size_t>(threadIndex())];
            std::fill(local.begin(), local.end(), 0.0);

            #pragma omp for schedule(static)
            for (size_t i = first; i < last; i++) {
                const double S = sigmoid(K, linearEvaluation(data, i, params));
                const double dE = lossDerivative(loss, K, targets[i], S);
                totalLoss += lossOf(loss, targets[i], S);

                const double mgBase = dE * data.mgFactor[i];
                const double egBase = dE * data.egFactor[i];
                for (const auto& c : data.coefficientsOf(i)) {
                    local[c.index] += mgBase * c.weight;
                    local[P + c.index] += egBase * c.weight;
                }
            }
        }
        // clang-format on

        const double scale = 1.0 / static_cast<double>(last - first);
        std::fill(gradient.begin(), gradient.end(), 0.0);
        for (const auto& local : m_local) {
            for (size_t i = 0; i < m_size; i++) {
                gradient[i] += local[i] * scale;
            }
        }

        return totalLoss;
    }

private:
    size_t m_size;
    std::vector<Parameters> m_local;
};

/* how often each parameter is used - parameters that are hardly ever used can't be tuned reliably */
inline std::vector<uint64_t> computeCoverage(const Dataset& data)
{
    std::vector<uint64_t> coverage(data.parameters(), 0);
    for (const auto& c : data.coefficients) {
        coverage[c.index]++;
    }

    return coverage;
}

/* deviation between the linear evaluation with the engine's current values and its static evaluation
 * a large deviation means that a term isn't traced correctly or the factors are wrong */
struct TraceCheck {
    double averageDeviation;
    double maxDeviation;
    size_t worstPosition;
};

inline TraceCheck checkTraces(const Dataset& data)
{
    double total = 0.0;
    double worst = 0.0;
    size_t worstIndex = 0;

    for (size_t i = 0; i < data.size(); i++) {
        const double deviation = std::abs(linearEvaluation(data, i, data.layout.current) - data.staticEval[i]);
        total += deviation;
        if (deviation > worst) {
            worst = deviation;
            worstIndex = i;
        }
    }

    return { data.size() == 0 ? 0.0 : total / static_cast<double>(data.size()), worst, worstIndex };
}

/*
 * approximate standard error of each parameter (gauss-newton / least squares):
 *
 *   se_i = sqrt(residual variance / sum_j (dS_j / dtheta_i)^2)
 *
 * this ignores correlations between parameters (eg. piece values vs psqt), so it underestimates the
 * uncertainty of strongly correlated parameters - but it's a good indicator of which parameters the
 * data hardly constrains. |value| / se < 2 means the value is mostly noise.
 */
inline Parameters standardErrors(const Dataset& data, std::span<const float> targets, const Parameters& params, double K)
{
    const size_t P = data.parameters();
    std::vector<Parameters> local(static_cast<size_t>(threadCount()), Parameters(2 * P));
    double residual = 0.0;

    // clang-format off
    #pragma omp parallel reduction(+ : residual)
    {
        auto& curvature = local[static_cast<size_t>(threadIndex())];

        #pragma omp for schedule(static)
        for (size_t i = 0; i < data.size(); i++) {
            const double S = sigmoid(K, linearEvaluation(data, i, params));
            residual += (targets[i] - S) * (targets[i] - S);

            const double dS = K / 400.0 * S * (1.0 - S);
            const double mgBase = dS * data.mgFactor[i];
            const double egBase = dS * data.egFactor[i];
            for (const auto& c : data.coefficientsOf(i)) {
                curvature[c.index] += (mgBase * c.weight) * (mgBase * c.weight);
                curvature[P + c.index] += (egBase * c.weight) * (egBase * c.weight);
            }
        }
    }
    // clang-format on

    const double variance = residual / static_cast<double>(std::max<size_t>(data.size(), 1));

    Parameters se(2 * P, 0.0);
    for (size_t i = 0; i < 2 * P; i++) {
        double curvature = 0.0;
        for (const auto& l : local) {
            curvature += l[i];
        }

        se[i] = curvature > 0.0 ? std::sqrt(variance / curvature) : std::numeric_limits<double>::infinity();
    }

    return se;
}

}
