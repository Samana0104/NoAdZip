#pragma once

#include "NBlockCipher.h"
#include "NFileReader.h"

namespace NoAdZip
{

// Shows a part of a file that is encrypted with AES in its plain form. Any place can be read without reading what is in front of it.
class NCipherView final
{
public:
    NCipherView() = delete;

    // Mixed with encrypted counters (CTR). counter: of the first block, and the following ones count up as one large number
    [[nodiscard]] static NFileReaderPtr OpenCounter(const NFileReaderPtr& file, const NExtent& data, const QByteArray& key, const NBlockCipher::NBlock& counter);
    // A chain of blocks (CBC). start: what was mixed with the first block
    [[nodiscard]] static NFileReaderPtr OpenChain(const NFileReaderPtr& file, const NExtent& data, const QByteArray& key, const NBlockCipher::NBlock& start);
};

}
