#pragma once

/*
 * mtune - optimizers and learning rate schedules
 *
 * the learning rate is in evaluation units: adam style optimizers move each parameter by roughly
 * the learning rate per step, independent of the gradient's magnitude.
 *
 *   adam:  the default - Kingma & Ba
 *   adamw: adam with decoupled weight decay (pulls parameters towards 0 - regularizes rarely used terms)
 *   nadam: adam with nesterov momentum - often converges in fewer epochs
 */

#include "mtune/model.h"

#include <cmath>
#include <numbers>
#include <string_view>

namespace mtune {

enum class OptimizerType : uint8_t {
    Adam,
    AdamW,
    NAdam,
};

struct OptimizerConfig {
    OptimizerType type = OptimizerType::Adam;
    double beta1 = 0.9;
    double beta2 = 0.999;
    double epsilon = 1e-8;
    double weightDecay = 0.0; /* adamw only, per step and relative to the learning rate */

    /* textbook adam divides the moments by (1 - beta^t) so the first steps aren't biased towards 0.
     * without it (as in the ethereal / weiss tuners) the first ~1000 steps are ~3x larger, which
     * helps when starting from zero - so it's off by default */
    bool biasCorrection = false;
};

class Optimizer {
public:
    Optimizer(const OptimizerConfig& config, size_t size)
        : m_config(config)
        , m_momentum(size, 0.0)
        , m_velocity(size, 0.0)
    {
    }

    void step(Parameters& params, const Parameters& gradient, double learningRate)
    {
        m_step++;

        const double b1 = m_config.beta1;
        const double b2 = m_config.beta2;
        const double correction1 = m_config.biasCorrection ? 1.0 - std::pow(b1, static_cast<double>(m_step)) : 1.0;
        const double correction2 = m_config.biasCorrection ? 1.0 - std::pow(b2, static_cast<double>(m_step)) : 1.0;

        for (size_t i = 0; i < params.size(); i++) {
            const double g = gradient[i];
            m_momentum[i] = b1 * m_momentum[i] + (1.0 - b1) * g;
            m_velocity[i] = b2 * m_velocity[i] + (1.0 - b2) * g * g;

            const double vHat = m_velocity[i] / correction2;
            double mHat = m_momentum[i] / correction1;

            if (m_config.type == OptimizerType::NAdam) {
                /* look ahead: apply this step's momentum once more */
                mHat = b1 * mHat + (1.0 - b1) * g / correction1;
            }

            params[i] -= learningRate * mHat / (std::sqrt(vHat) + m_config.epsilon);

            if (m_config.type == OptimizerType::AdamW) {
                params[i] -= learningRate * m_config.weightDecay * params[i];
            }
        }
    }

    size_t steps() const
    {
        return m_step;
    }

private:
    OptimizerConfig m_config;
    Parameters m_momentum;
    Parameters m_velocity;
    size_t m_step {};
};

enum class ScheduleType : uint8_t {
    Constant,
    Step, /* lr * rate^(epoch / every) */
    Cosine, /* linear warmup, then cosine decay from lr to lr * minFactor */
};

struct ScheduleConfig {
    ScheduleType type = ScheduleType::Step;
    double learningRate = 1.0;
    size_t dropEvery = 25; /* step */
    double dropRate = 0.3; /* step */
    size_t warmupEpochs = 0;
    double minFactor = 0.01; /* cosine: final learning rate relative to the initial */
};

/* learning rate at a fractional epoch (0 = start of training) */
inline double learningRateAt(const ScheduleConfig& config, double epoch, size_t epochs)
{
    if (config.warmupEpochs > 0 && epoch < static_cast<double>(config.warmupEpochs)) {
        return config.learningRate * (epoch + 1e-3) / static_cast<double>(config.warmupEpochs);
    }

    switch (config.type) {
    case ScheduleType::Constant:
        return config.learningRate;
    case ScheduleType::Step:
        return config.learningRate * std::pow(config.dropRate, std::floor(epoch / static_cast<double>(std::max<size_t>(config.dropEvery, 1))));
    case ScheduleType::Cosine: {
        const double start = static_cast<double>(config.warmupEpochs);
        const double progress = std::clamp((epoch - start) / std::max(1.0, static_cast<double>(epochs) - start), 0.0, 1.0);
        const double factor = config.minFactor + (1.0 - config.minFactor) * 0.5 * (1.0 + std::cos(std::numbers::pi * progress));
        return config.learningRate * factor;
    }
    }

    return config.learningRate;
}

constexpr std::string_view toString(OptimizerType type)
{
    switch (type) {
    case OptimizerType::Adam:
        return "adam";
    case OptimizerType::AdamW:
        return "adamw";
    case OptimizerType::NAdam:
        return "nadam";
    }
    return "?";
}

constexpr std::string_view toString(ScheduleType type)
{
    switch (type) {
    case ScheduleType::Constant:
        return "constant";
    case ScheduleType::Step:
        return "step";
    case ScheduleType::Cosine:
        return "cosine";
    }
    return "?";
}

constexpr std::string_view toString(Loss loss)
{
    return loss == Loss::Mse ? "mse" : "bce";
}

}
