#pragma once

#include "NZpaqMachine.h"

namespace NoAdZip
{

// Predicts the next bit in a ZPAQ block. The archive describes the model: a list of components,
// each of which makes a prediction from a context or from the predictions before it. The last one counts.
class NZpaqModel final
{
public:
    enum class NKind : quint8
    {
        CONSTANT = 1,
        DIRECT, // a prediction for each context
        HISTORY,
        MATCH,
        AVERAGE,
        MIX_TWO,
        MIX,
        HISTORY_MIX,
        REFINE
    };
    struct NComponent
    {
        NKind kind = NKind::CONSTANT;
        std::array<quint8, 5> args{};
    };

    // Returns the number of bytes that describe a component, with its kind.
    [[nodiscard]] static size_t GetDescriptionSize(quint8 kind);
    // Bytes that the components need
    [[nodiscard]] static quint64 GetMemory(const std::vector<NComponent>& components);

    // machine: computes the contexts from each byte
    NZpaqModel(const std::vector<NComponent>& components, NZpaqMachine machine);

    // The probability of a 1, up to 32767
    [[nodiscard]] int Predict();
    void Update(int bit);

private:
    struct NState
    {
        NComponent info;
        quint32 limit = 0; // of the counts in the cells, or the highest row of weights
        size_t cell = 0;   // the entry in use
        size_t row = 0;    // of rows
        std::vector<quint32> cells;
        std::vector<qint32> weights;
        std::vector<quint8> rows; // bit histories, or the last bytes for MATCH
        // For MATCH
        quint32 matchSize = 0;
        quint32 distance = 0;
        int expectedBit = 0;
        int bitCount = 0;
        quint32 position = 0;
    };

    void Prepare(size_t index);
    // Finds the bit histories for a context, or makes room for them.
    [[nodiscard]] static size_t FindRow(std::vector<quint8>& rows, int bits, quint32 context);
    void UpdateMatch(NState& state, quint32 context, int bit) const;
    static void Train(NState& state, int bit);

    std::vector<NState> states;
    std::vector<quint32> contexts;
    std::vector<int> predictions;
    NZpaqMachine machine;
    quint32 partialByte = 1; // the bits of the current byte after a 1
    quint32 bitContext = 1;  // the same in a form for the bit histories
};

}
