#pragma once

/*
 * mtune - command line options
 *
 * shared by the standalone mtune binary and engine specific tuners, so every tuner built on mtune
 * understands the same flags. unknown arguments are left for the caller.
 */

#include "mtune/tuner.h"

#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace mtune {

struct Options {
    Config config;
    size_t maxPositions = std::numeric_limits<size_t>::max();
    std::string jsonOutput;
    std::string logOutput;
    bool plain = false;
};

inline constexpr std::string_view s_optionsHelp = R"(tuning options:
  --epochs N            passes over the training data (default 100)
  --batch N             positions per step, 0 = full batch (default 16384)
  --optimizer NAME      adam | adamw | nadam (default adam)
  --weight-decay X      adamw weight decay (default 0)
  --bias-correction     textbook adam bias correction (default off - larger first steps)
  --lr X                learning rate in eval units (default 1.0)
  --schedule NAME       step | cosine | constant (default step)
  --drop-every N        step: epochs between lr drops (default 25)
  --drop-rate X         step: lr multiplier per drop (default 0.3)
  --warmup N            epochs of linear lr warmup (default 0)
  --min-lr X            cosine: final lr relative to the initial (default 0.01)
  --loss NAME           mse | bce (default mse)
  --k X                 fixed K (default: fitted to the engine's static eval)
  --lambda X            target = lambda * result + (1 - lambda) * score (default 1.0, needs scores)
  --init NAME           zero | current (default zero)
  --validation X        fraction kept for validation (default 0.1)
  --patience N          stop after N epochs without validation improvement (default 0 = off)
  --checkpoint N        epochs between checkpoints / results (default 10)
  --positions N         max positions to load
  --threads N           threads (default all)
  --seed N              shuffle seed
  --json FILE           write the results with statistics as json
  --log FILE            write progress as json lines
  --plain               plain output instead of the live dashboard
)";

namespace detail {

template<typename T>
T parseNumber(std::string_view flag, std::string_view value)
{
    try {
        if constexpr (std::is_floating_point_v<T>) {
            return static_cast<T>(std::stod(std::string(value)));
        } else {
            return static_cast<T>(std::stoll(std::string(value)));
        }
    } catch (const std::exception&) {
        throw std::invalid_argument(std::string("invalid value for ") + std::string(flag) + ": " + std::string(value));
    }
}

}

/* parses the known options and returns the remaining arguments - throws std::invalid_argument on bad values */
inline std::vector<std::string> parseOptions(const std::vector<std::string>& args, Options& options)
{
    std::vector<std::string> rest;
    auto& c = options.config;

    for (size_t i = 0; i < args.size(); i++) {
        const std::string_view flag = args[i];

        if (flag == "--plain") {
            options.plain = true;
            continue;
        }

        if (flag == "--bias-correction") {
            c.optimizer.biasCorrection = true;
            continue;
        }

        if (!flag.starts_with("--")) {
            rest.push_back(args[i]);
            continue;
        }

        if (i + 1 >= args.size()) {
            throw std::invalid_argument(std::string("missing value for ") + std::string(flag));
        }

        const std::string_view value = args[++i];

        if (flag == "--epochs")
            c.epochs = detail::parseNumber<size_t>(flag, value);
        else if (flag == "--batch")
            c.batchSize = detail::parseNumber<size_t>(flag, value);
        else if (flag == "--lr")
            c.schedule.learningRate = detail::parseNumber<double>(flag, value);
        else if (flag == "--weight-decay")
            c.optimizer.weightDecay = detail::parseNumber<double>(flag, value);
        else if (flag == "--drop-every")
            c.schedule.dropEvery = detail::parseNumber<size_t>(flag, value);
        else if (flag == "--drop-rate")
            c.schedule.dropRate = detail::parseNumber<double>(flag, value);
        else if (flag == "--warmup")
            c.schedule.warmupEpochs = detail::parseNumber<size_t>(flag, value);
        else if (flag == "--min-lr")
            c.schedule.minFactor = detail::parseNumber<double>(flag, value);
        else if (flag == "--k")
            c.K = detail::parseNumber<double>(flag, value);
        else if (flag == "--lambda")
            c.lambda = detail::parseNumber<double>(flag, value);
        else if (flag == "--validation")
            c.validationFraction = detail::parseNumber<double>(flag, value);
        else if (flag == "--patience")
            c.patience = detail::parseNumber<size_t>(flag, value);
        else if (flag == "--checkpoint")
            c.checkpointInterval = detail::parseNumber<size_t>(flag, value);
        else if (flag == "--threads")
            c.threads = detail::parseNumber<int>(flag, value);
        else if (flag == "--seed")
            c.seed = detail::parseNumber<uint64_t>(flag, value);
        else if (flag == "--positions")
            options.maxPositions = detail::parseNumber<size_t>(flag, value);
        else if (flag == "--json")
            options.jsonOutput = value;
        else if (flag == "--log")
            options.logOutput = value;
        else if (flag == "--optimizer") {
            if (value == "adam")
                c.optimizer.type = OptimizerType::Adam;
            else if (value == "adamw")
                c.optimizer.type = OptimizerType::AdamW;
            else if (value == "nadam")
                c.optimizer.type = OptimizerType::NAdam;
            else
                throw std::invalid_argument("unknown optimizer: " + std::string(value));
        } else if (flag == "--schedule") {
            if (value == "step")
                c.schedule.type = ScheduleType::Step;
            else if (value == "cosine")
                c.schedule.type = ScheduleType::Cosine;
            else if (value == "constant")
                c.schedule.type = ScheduleType::Constant;
            else
                throw std::invalid_argument("unknown schedule: " + std::string(value));
        } else if (flag == "--loss") {
            if (value == "mse")
                c.loss = Loss::Mse;
            else if (value == "bce")
                c.loss = Loss::Bce;
            else
                throw std::invalid_argument("unknown loss: " + std::string(value));
        } else if (flag == "--init") {
            if (value == "zero")
                c.init = Init::Zero;
            else if (value == "current")
                c.init = Init::Current;
            else
                throw std::invalid_argument("unknown init: " + std::string(value));
        } else {
            /* unknown flag: leave it (and its value) to the caller */
            rest.push_back(args[i - 1]);
            rest.push_back(args[i]);
        }
    }

    return rest;
}

}
