#pragma once

#include "NPdfFile.h"

namespace NoAdZip
{

class NPdfParser;

// A function in a PDF file, which turns some numbers into others. Special inks need it to become normal colors.
class NPdfFunction final
{
public:
    // Returns nullptr for unknown kinds.
    [[nodiscard]] static std::shared_ptr<const NPdfFunction> Open(const NPdfFile& file, const NPdfValue& value, int depth = 0);

    [[nodiscard]] std::vector<double> Run(std::span<const double> input) const;

private:
    enum class NType : quint8
    {
        TABLE = 0,
        CURVE = 2,
        PARTS = 3,
        PROGRAM = 4
    };
    struct NStep
    {
        QByteArray word; // empty for a number
        double number = 0;
        std::vector<NStep> steps; // between { and }
    };

    [[nodiscard]] static std::vector<double> ReadNumbers(const NPdfFile& file, const NPdfValue& list);
    [[nodiscard]] static std::vector<NStep> ReadSteps(NPdfParser& parser, int depth);
    void RunTable(std::span<const double> input, std::vector<double>& output) const;
    void RunParts(double input, std::vector<double>& output) const;
    static void RunSteps(std::span<const NStep> steps, std::vector<double>& stack, int& left);

    NType type = NType::CURVE;
    std::vector<double> domain;
    std::vector<double> range;
    std::vector<double> first; // of a curve
    std::vector<double> last;
    double exponent = 1;
    std::vector<qint64> sizes; // of a table
    std::vector<double> encode;
    std::vector<double> decode;
    unsigned bits = 0;
    QByteArray samples;
    std::vector<double> bounds;
    std::vector<std::shared_ptr<const NPdfFunction>> parts;
    std::vector<NStep> steps;
};

using NPdfFunctionPtr = std::shared_ptr<const NPdfFunction>;

}
