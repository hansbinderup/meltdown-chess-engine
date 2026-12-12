/*
 * meltdown tuner - meltdown's evaluation traced into mtune
 *
 *   meltdown-tuner [book] [options]           trace the book, tune and write tuned_terms.h
 *   meltdown-tuner export [book] <out.mtd>    only trace the book - tune the file with 'mtune tune'
 */

#include "tuner/traces.h"
#include "tuner/tuned_terms_writer.h"

#include "mtune/mtune.h"

#include "fmt/base.h"

#include <algorithm>
#include <exception>
#include <string>
#include <vector>

namespace {

constexpr std::string_view s_defaultBook { TRAINING_DATA_PATH };
constexpr std::string_view s_generatedFile { GENERATED_FILE };

/* writes tuned_terms.h at every checkpoint - an interrupted tuning still leaves the best terms so far */
class TunedTermsWriter : public mtune::Observer {
public:
    TunedTermsWriter(const mtune::Layout& layout, const mtune::Config& config, std::string jsonPath)
        : m_layout(layout)
        , m_config(config)
        , m_jsonPath(std::move(jsonPath))
    {
    }

    void onCheckpoint(const mtune::Result& result) override
    {
        tuner::writeTunedTerms(std::string(s_generatedFile), m_layout, result, m_config);
        if (!m_jsonPath.empty()) {
            mtune::writeJson(m_jsonPath, m_layout, result);
        }
    }

private:
    const mtune::Layout& m_layout;
    const mtune::Config& m_config;
    std::string m_jsonPath;
};

int exportBook(const std::string& book, const std::string& output, const mtune::Options& options)
{
    mtune::TraceWriter writer(output, tuner::createLayout());
    const size_t count = tuner::traceBook(book, options.maxPositions, [&](const auto& info, auto trace) { writer.add(info, trace); });

    fmt::println("wrote {} positions to {}", count, output);
    return count > 0 ? 0 : 1;
}

int tune(const std::string& book, mtune::Options options)
{
    fmt::println("tracing {}..", book);

    mtune::Dataset data(tuner::createLayout());
    data.reserve(std::min<size_t>(options.maxPositions, 8'000'000));
    tuner::traceBook(book, options.maxPositions, [&](const auto& info, auto trace) { data.add(info, trace); });

    if (data.size() == 0) {
        return 1;
    }

    const mtune::Layout layout = data.layout;

    mtune::Dashboard dashboard({ .title = "MELTDOWN TUNER", .plain = options.plain });
    TunedTermsWriter termsWriter(layout, options.config, options.jsonOutput);
    std::vector<mtune::Observer*> observers { &dashboard, &termsWriter };

    std::optional<mtune::JsonlLogger> logger;
    if (!options.logOutput.empty()) {
        observers.push_back(&logger.emplace(options.logOutput));
    }

    mtune::Observers all(observers);
    mtune::Tuner tuner(std::move(data), options.config);
    const auto result = tuner.run(all);

    mtune::writeReport(stdout, layout, result);
    fmt::println("\nResults have been written to {}", s_generatedFile);
    return 0;
}

}

int main(int argc, char** argv)
{
    std::vector<std::string> args(argv + 1, argv + argc);

    try {
        mtune::Options options;

        /* meltdown defaults: K is fixed as search margins etc. depend on the scale of the evaluation */
        options.config.K = 3.0;

        const bool help = std::ranges::any_of(args, [](const auto& a) { return a == "help" || a == "--help" || a == "-h"; });
        auto rest = help ? std::vector<std::string> {} : mtune::parseOptions(args, options);

        if (help) {
            fmt::println("usage:\n"
                         "  meltdown-tuner [book] [options]           trace the book, tune and write tuned_terms.h\n"
                         "  meltdown-tuner export [book] <out.mtd>    trace the book for 'mtune tune'\n\n"
                         "the default book is {}\n"
                         "K defaults to 3.0 for meltdown (use --k to change it)\n\n{}",
                s_defaultBook, mtune::s_optionsHelp);
            return 0;
        }

        if (!rest.empty() && rest[0] == "export") {
            if (rest.size() == 2) {
                return exportBook(std::string(s_defaultBook), rest[1], options);
            }
            if (rest.size() == 3) {
                return exportBook(rest[1], rest[2], options);
            }

            fmt::println("usage: meltdown-tuner export [book] <out.mtd>");
            return 1;
        }

        if (rest.size() > 1) {
            fmt::println("unexpected arguments - see 'meltdown-tuner help'");
            return 1;
        }

        return tune(rest.empty() ? std::string(s_defaultBook) : rest[0], options);
    } catch (const std::exception& e) {
        fmt::println(stderr, "error: {}", e.what());
        return 1;
    }
}
