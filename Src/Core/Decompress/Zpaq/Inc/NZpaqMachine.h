#pragma once

#include <QtTypes>

namespace NoAdZip
{

// Runs the programs in ZPAQ archives. They compute the contexts for the model, or undo a filter such as LZ77 or BWT.
class NZpaqMachine final
{
public:
    static constexpr int MAX_BITS = 32;

    // hashBits, memoryBits: the sizes of the two arrays of the program
    NZpaqMachine(std::span<const quint8> program, int hashBits, int memoryBits);

    // Starts the program for the next input.
    void Start(quint32 input);
    // Returns true when the program is done with its input, or false when out holds maxOut bytes.
    // Without out, the output is dropped. Takes the number of steps from steps, and throws DAMAGED if they are not enough.
    [[nodiscard]] bool Run(std::vector<quint8>* out, size_t maxOut, quint64& steps);
    [[nodiscard]] quint32 GetHash(size_t index) const;
    [[nodiscard]] quint64 GetArraySize() const; // numbers in both arrays

private:
    static constexpr size_t GUARD_SIZE = 128; // jumps go at most this far

    std::vector<quint8> code; // with zeros around it, which stop the program with an error
    size_t codeSize;
    std::vector<quint32> hashes;
    std::vector<quint8> memory;
    std::array<quint32, 256> registers{};
    quint32 a = 0;
    quint32 b = 0;
    quint32 c = 0;
    quint32 d = 0;
    bool flag = false;
    size_t pos = 0; // in code
};

}
