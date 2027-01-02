#pragma once

#include "NInputBuffer.h"

namespace NoAdZip
{

// A whole stream of LZFSE, as in .lzfse files. Only its blocks say how large they are.
class NLzfseDecoder final : public NByteSource
{
public:
    explicit NLzfseDecoder(NInputPtr input);

    // True for the first bytes of a stream
    [[nodiscard]] static bool IsMatch(const QByteArray& head);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    // Returns false at the end.
    [[nodiscard]] bool ReadBlock();
    // Adds data from the input to the packed block.
    void Load(size_t size);

    NInputPtr input;
    std::vector<quint8> packed;
    std::vector<quint8> data; // what matches can refer to, and the current block
    size_t readPos = 0;
    size_t storedLeft = 0; // of a block that is not packed
};

}
