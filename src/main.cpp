#include "interface/uci_handler.h"
#include "tools/bench.h"
#include "tools/datagen.h"
#include "tools/rescore.h"

int main(int argc, char** argv)
{
    const auto args = std::span(argv, argc);

    /* datagen <key=value>... -> see tools::DatagenConfig */
    if (args.size() >= 2 && std::strcmp(args[1], "datagen") == 0) {
        tools::DatagenConfig config;
        for (const auto arg : args.subspan(2)) {
            if (const auto invalid = config.parse(arg)) {
                fmt::println(stderr, "invalid datagen argument: {}", *invalid);
                return 1;
            }
        }

        return tools::Datagen::run(config);
    }

    /* rescore <key=value>... -> see tools::RescoreConfig */
    if (args.size() >= 2 && std::strcmp(args[1], "rescore") == 0) {
        tools::RescoreConfig config;
        for (const auto arg : args.subspan(2)) {
            if (const auto invalid = config.parse(arg)) {
                fmt::println(stderr, "invalid rescore argument: {}", *invalid);
                return 1;
            }
        }

        return tools::Rescore::run(config);
    }

    for (const auto arg : args) {
        if (std::strcmp(arg, "bench") == 0) {
            evaluation::Evaluator evaluator {};
            tools::Bench::run(evaluator);
            return 0;
        }
    }

    interface::printEngineInfo();
    UciHandler::run();

    return 0;
}
