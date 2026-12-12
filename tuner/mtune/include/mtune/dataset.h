#pragma once

/*
 * mtune - dataset
 *
 * a dataset holds the traced positions in a compact CSR layout (all coefficients of all positions
 * in one contiguous array) together with the term layout and the engine's current values.
 *
 * it can be built in memory (Dataset::add) or streamed to / loaded from a .mtd file, which is how
 * an engine hands its traces to the standalone tuner. the file format (little endian):
 *
 *   header:
 *     char[8]   magic "MTUNEDS1"
 *     u32       number of term tables
 *     per table: u16 name length, name bytes, u32 size
 *     f64[2*P]  current values, mg[0..P) then eg[0..P)     (P = sum of all table sizes)
 *   then until end of file, per position:
 *     f32       result            (0.0 loss, 0.5 draw, 1.0 win - white's point of view)
 *     f32       score             (search score in engine units, white's pov - NaN when unknown)
 *     f32       mg factor         (everything the engine multiplies the mg score with: phase, ...)
 *     f32       eg factor         (same for eg: phase, eg scale factor, 50 move scaling, ...)
 *     f32       offset            (untraced part of the evaluation, white's pov - added as is)
 *     f32       static eval       (the engine's static evaluation, white's pov)
 *     u16       number of coefficients
 *     per coefficient: u16 parameter index, i16 weight
 *
 * linear evaluation of a position:  mgFactor * sum(w * mg[i]) + egFactor * sum(w * eg[i]) + offset
 */

#include "mtune/trace.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <numeric>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace mtune {

inline constexpr char s_fileMagic[8] = { 'M', 'T', 'U', 'N', 'E', 'D', 'S', '1' };
inline constexpr size_t s_maxParameters = std::numeric_limits<uint16_t>::max() + 1;

enum Phase : uint8_t {
    Mg = 0,
    Eg = 1,
};

struct Coefficient {
    uint16_t index;
    int16_t weight;
};

/* everything about a position except its coefficients */
struct PositionInfo {
    float result;
    float score = std::numeric_limits<float>::quiet_NaN();
    float mgFactor;
    float egFactor;
    float offset = 0.0f;
    float staticEval;
};

/* a named table of parameters as seen by the tuner */
struct Table {
    std::string name;
    uint32_t size;
    uint32_t offset; /* index of the first parameter */
};

/* the term layout of an engine: tables + the values the engine currently uses */
struct Layout {
    std::vector<Table> tables;
    std::vector<double> current; /* 2 * parameters: mg values followed by eg values */

    size_t parameters() const
    {
        return tables.empty() ? 0 : tables.back().offset + tables.back().size;
    }

    template<size_t N>
    static Layout fromInfos(const std::array<TermInfo, N>& infos)
    {
        Layout layout;
        uint32_t offset = 0;
        for (const auto& info : infos) {
            layout.tables.push_back({ std::string(info.name), info.size, offset });
            offset += info.size;
        }

        if (offset > s_maxParameters) {
            throw std::runtime_error("mtune: too many parameters (max 65536 per phase)");
        }

        layout.current.assign(2 * offset, 0.0);
        return layout;
    }

    void setCurrent(size_t index, double mg, double eg)
    {
        current[index] = mg;
        current[parameters() + index] = eg;
    }

    /* "psqtKnights[12]" */
    std::string parameterName(size_t index) const
    {
        for (const auto& table : tables) {
            if (index < table.offset + table.size) {
                return table.size == 1 ? table.name : table.name + "[" + std::to_string(index - table.offset) + "]";
            }
        }

        return "?";
    }
};

namespace detail {

struct FileCloser {
    void operator()(std::FILE* f) const
    {
        std::fclose(f);
    }
};

using File = std::unique_ptr<std::FILE, FileCloser>;

inline File openFile(const std::string& path, const char* mode)
{
    File f(std::fopen(path.c_str(), mode));
    if (!f) {
        throw std::runtime_error("mtune: could not open " + path);
    }

    return f;
}

template<typename T>
void writeValue(std::FILE* f, const T& value)
{
    std::fwrite(&value, sizeof(T), 1, f);
}

template<typename T>
T readValue(const uint8_t*& ptr, const uint8_t* end)
{
    if (static_cast<size_t>(end - ptr) < sizeof(T)) {
        throw std::runtime_error("mtune: unexpected end of dataset file");
    }

    T value;
    std::memcpy(&value, ptr, sizeof(T));
    ptr += sizeof(T);
    return value;
}

/* turns a dense trace into its non zero coefficients */
inline void sparsify(std::span<const int16_t> trace, std::vector<Coefficient>& out)
{
    for (size_t i = 0; i < trace.size(); i++) {
        if (trace[i] != 0) {
            out.push_back({ static_cast<uint16_t>(i), trace[i] });
        }
    }
}

inline void writeHeader(std::FILE* f, const Layout& layout)
{
    std::fwrite(s_fileMagic, 1, sizeof(s_fileMagic), f);
    writeValue<uint32_t>(f, static_cast<uint32_t>(layout.tables.size()));
    for (const auto& table : layout.tables) {
        writeValue<uint16_t>(f, static_cast<uint16_t>(table.name.size()));
        std::fwrite(table.name.data(), 1, table.name.size(), f);
        writeValue<uint32_t>(f, table.size);
    }

    std::fwrite(layout.current.data(), sizeof(double), layout.current.size(), f);
}

inline void writePosition(std::FILE* f, const PositionInfo& info, std::span<const Coefficient> coefficients)
{
    const float values[] = { info.result, info.score, info.mgFactor, info.egFactor, info.offset, info.staticEval };
    std::fwrite(values, sizeof(float), std::size(values), f);
    writeValue<uint16_t>(f, static_cast<uint16_t>(coefficients.size()));
    std::fwrite(coefficients.data(), sizeof(Coefficient), coefficients.size(), f);
}

}

/*
 * streams traced positions to a .mtd file - used by the engine's tracing build
 * memory usage is constant, so arbitrarily large data sets can be exported
 */
class TraceWriter {
public:
    TraceWriter(const std::string& path, const Layout& layout)
        : m_file(detail::openFile(path, "wb"))
        , m_parameters(layout.parameters())
    {
        detail::writeHeader(m_file.get(), layout);
    }

    void add(const PositionInfo& info, std::span<const int16_t> trace)
    {
        if (trace.size() != m_parameters) {
            throw std::runtime_error("mtune: trace size does not match the layout");
        }

        m_buffer.clear();
        detail::sparsify(trace, m_buffer);
        detail::writePosition(m_file.get(), info, m_buffer);
        m_count++;
    }

    size_t count() const
    {
        return m_count;
    }

private:
    detail::File m_file;
    size_t m_parameters;
    size_t m_count {};
    std::vector<Coefficient> m_buffer;
};

/*
 * all positions in memory, struct of arrays + CSR coefficients
 * position i owns coefficients [begin[i], begin[i + 1])
 */
class Dataset {
public:
    Layout layout;

    std::vector<float> result;
    std::vector<float> score;
    std::vector<float> mgFactor;
    std::vector<float> egFactor;
    std::vector<float> offset;
    std::vector<float> staticEval;
    std::vector<uint64_t> begin { 0 };
    std::vector<Coefficient> coefficients;

    Dataset() = default;
    explicit Dataset(Layout l)
        : layout(std::move(l))
    {
    }

    size_t size() const
    {
        return result.size();
    }

    size_t parameters() const
    {
        return layout.parameters();
    }

    bool hasScores() const
    {
        return !score.empty() && !std::isnan(score.front());
    }

    std::span<const Coefficient> coefficientsOf(size_t i) const
    {
        return { coefficients.data() + begin[i], coefficients.data() + begin[i + 1] };
    }

    void reserve(size_t positions, size_t coefficientsPerPosition = 64)
    {
        for (auto* v : { &result, &score, &mgFactor, &egFactor, &offset, &staticEval }) {
            v->reserve(positions);
        }

        begin.reserve(positions + 1);
        coefficients.reserve(positions * coefficientsPerPosition);
    }

    /* adds a position from a dense trace (see flatTrace) */
    void add(const PositionInfo& info, std::span<const int16_t> trace)
    {
        if (trace.size() != parameters()) {
            throw std::runtime_error("mtune: trace size does not match the layout");
        }

        detail::sparsify(trace, coefficients);
        pushInfo(info);
    }

    /* adds a position from its non zero coefficients */
    void add(const PositionInfo& info, std::span<const Coefficient> coeffs)
    {
        coefficients.insert(coefficients.end(), coeffs.begin(), coeffs.end());
        pushInfo(info);
    }

    void save(const std::string& path) const
    {
        const auto f = detail::openFile(path, "wb");

        detail::writeHeader(f.get(), layout);
        for (size_t i = 0; i < size(); i++) {
            detail::writePosition(f.get(), info(i), coefficientsOf(i));
        }
    }

    static Dataset load(const std::string& path, size_t maxPositions = std::numeric_limits<size_t>::max())
    {
        const auto f = detail::openFile(path, "rb");

        std::fseek(f.get(), 0, SEEK_END);
        const long fileSize = std::ftell(f.get());
        std::fseek(f.get(), 0, SEEK_SET);

        std::vector<uint8_t> bytes(static_cast<size_t>(fileSize));
        if (std::fread(bytes.data(), 1, bytes.size(), f.get()) != bytes.size()) {
            throw std::runtime_error("mtune: could not read " + path);
        }

        const uint8_t* ptr = bytes.data();
        const uint8_t* end = ptr + bytes.size();

        if (bytes.size() < sizeof(s_fileMagic) || std::memcmp(ptr, s_fileMagic, sizeof(s_fileMagic)) != 0) {
            throw std::runtime_error("mtune: " + path + " is not an mtune dataset");
        }
        ptr += sizeof(s_fileMagic);

        Layout layout;
        const auto tables = detail::readValue<uint32_t>(ptr, end);
        uint32_t offset = 0;
        for (uint32_t t = 0; t < tables; t++) {
            const auto nameLength = detail::readValue<uint16_t>(ptr, end);
            if (static_cast<size_t>(end - ptr) < nameLength) {
                throw std::runtime_error("mtune: unexpected end of dataset file");
            }

            std::string name(reinterpret_cast<const char*>(ptr), nameLength);
            ptr += nameLength;

            const auto size = detail::readValue<uint32_t>(ptr, end);
            layout.tables.push_back({ std::move(name), size, offset });
            offset += size;
        }

        layout.current.resize(2 * offset);
        for (auto& v : layout.current) {
            v = detail::readValue<double>(ptr, end);
        }

        Dataset data(std::move(layout));

        /* rough estimate to avoid reallocations: 6 floats + count + ~48 coefficients per position */
        data.reserve(std::min<size_t>(maxPositions, static_cast<size_t>(end - ptr) / (26 + 48 * 4) + 1), 48);

        while (ptr < end && data.size() < maxPositions) {
            PositionInfo info;
            info.result = detail::readValue<float>(ptr, end);
            info.score = detail::readValue<float>(ptr, end);
            info.mgFactor = detail::readValue<float>(ptr, end);
            info.egFactor = detail::readValue<float>(ptr, end);
            info.offset = detail::readValue<float>(ptr, end);
            info.staticEval = detail::readValue<float>(ptr, end);

            const auto count = detail::readValue<uint16_t>(ptr, end);
            if (static_cast<size_t>(end - ptr) < count * sizeof(Coefficient)) {
                throw std::runtime_error("mtune: unexpected end of dataset file");
            }

            const size_t first = data.coefficients.size();
            data.coefficients.resize(first + count);
            std::memcpy(data.coefficients.data() + first, ptr, count * sizeof(Coefficient));
            ptr += count * sizeof(Coefficient);

            data.pushInfo(info);
        }

        return data;
    }

    PositionInfo info(size_t i) const
    {
        return { result[i], score[i], mgFactor[i], egFactor[i], offset[i], staticEval[i] };
    }

    /* reorders all positions with a fixed seed - batches become random samples while staying contiguous */
    void shuffle(uint64_t seed)
    {
        std::vector<size_t> order(size());
        std::iota(order.begin(), order.end(), 0);
        std::mt19937_64 rng { seed };
        std::shuffle(order.begin(), order.end(), rng);

        Dataset shuffled(layout);
        shuffled.reserve(size(), coefficients.size() / std::max<size_t>(size(), 1) + 1);
        for (const size_t i : order) {
            shuffled.add(info(i), coefficientsOf(i));
        }

        *this = std::move(shuffled);
    }

    /* moves the positions [first, size) into a new dataset - eg. to split off a validation set */
    Dataset splitOff(size_t first)
    {
        Dataset tail(layout);
        tail.reserve(size() - first, coefficients.size() / std::max<size_t>(size(), 1) + 1);
        for (size_t i = first; i < size(); i++) {
            tail.add(info(i), coefficientsOf(i));
        }

        for (auto* v : { &result, &score, &mgFactor, &egFactor, &offset, &staticEval }) {
            v->resize(first);
            v->shrink_to_fit();
        }

        coefficients.resize(begin[first]);
        coefficients.shrink_to_fit();
        begin.resize(first + 1);
        begin.shrink_to_fit();

        return tail;
    }

private:
    void pushInfo(const PositionInfo& info)
    {
        result.push_back(info.result);
        score.push_back(info.score);
        mgFactor.push_back(info.mgFactor);
        egFactor.push_back(info.egFactor);
        offset.push_back(info.offset);
        staticEval.push_back(info.staticEval);
        begin.push_back(coefficients.size());
    }
};

}
