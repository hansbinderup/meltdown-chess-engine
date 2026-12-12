#pragma once

#include "evaluation/terms.h"
#include "magic_enum/magic_enum.hpp"
#include <cstddef>
#include <cstdint>

namespace tuner {

constexpr size_t s_epochs { 100 };
constexpr size_t s_gamePhases { magic_enum::enum_count<Phases>() };
constexpr size_t s_nTerms { sizeof(evaluation::Terms) / sizeof(evaluation::TermScore) };
constexpr double s_beta1 { 0.9 }; /* momementum */
constexpr double s_beta2 { 0.999 }; /* velocity */
constexpr size_t s_positions { 7153653 }; /* max amount of positions to load */
constexpr size_t s_threads { 14 };
constexpr size_t s_parameterPrintRate { 10 };

/* positions per gradient step - 0 means full batch (one step per epoch over all training positions)
 * mini-batches take many smaller steps per epoch so the error converges in far fewer epochs
 * the training data is shuffled once after unpacking and the batch order is shuffled every epoch */
constexpr size_t s_batchSize { 16384 };
constexpr uint64_t s_shuffleSeed { 0x6d656c74646f776e }; /* fixed seed: same data => same tuning */

/* every n'th position is kept out of training and only used to measure the validation error
 * a validation error that stops improving (or increases) while the training error drops means overfitting */
constexpr size_t s_validationInterval { 10 };

/* these can be configured */
constexpr double s_kValue { 3.0 }; /* modify if the tuning values are too high / low */

/* the K that best fits the current evaluation is always computed and printed
 * when enabled, the computed K is used for the tuning instead of s_kValue
 * NOTE: a different K changes the scale of all tuned values - search margins might need retuning */
constexpr bool s_useComputedK { false };
constexpr double s_learningRate { 1.0 }; /* AdamW handles learning rate adjustments */

/* every s_lrDropRate epochs the learning rate is multiplied by s_lrStepRate
 * mini-batch gradients are noisy, so the parameters keep jittering around the minimum by roughly the learning rate
 * lowering it towards the end lets them settle - with full batch this can be disabled (s_lrStepRate = 1.0) */
constexpr size_t s_lrDropRate { 25 };
constexpr double s_lrStepRate { 0.3 };

}
