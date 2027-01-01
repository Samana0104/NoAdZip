#pragma once

#include "NBlockEncoder.h"

namespace NoAdZip
{

// LZW as in the Unix program compress (.Z) and in ARC. It works from the start to the end, so there is only one thread.
class NLzwEncoder final : public NBlockEncoder
{
public:
    // maxBits: of a code. hasHeader: starts with the header of a .Z file
    explicit NLzwEncoder(unsigned maxBits, bool hasHeader = false);

    static constexpr unsigned COMPRESS_BITS = 16;

    [[nodiscard]] size_t GetBlockSize() const override;
    void Begin(NByteSink& sink) override;
    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, bool isLast, NByteSink& sink) override;
    void Finish(NByteSink& sink) override;

private:
    static constexpr unsigned MIN_BITS = 9;
    static constexpr unsigned TABLE_BITS = 18;
    static constexpr quint32 CLEAR_CODE = 256;
    static constexpr quint32 FIRST_CODE = 257;
    static constexpr quint32 NO_CODE = ~quint32{ 0 };

    struct NString
    {
        quint32 key = NO_CODE; // the code of the beginning, and the last byte
        quint32 code = 0;
    };

    void AddByte(quint8 value);
    void WriteCode(quint32 code);
    // Codes come in groups of 8. The rest of a group is lost when their size changes.
    void FillGroup();
    void WriteBits(quint32 value);
    void Clear();
    [[nodiscard]] NString& Find(quint32 key);

    unsigned maxBits;
    bool hasHeader;
    std::vector<NString> table;
    quint32 current = NO_CODE; // the string so far
    quint32 nextCode = FIRST_CODE;
    unsigned codeBits = MIN_BITS;
    unsigned groupPos = 0;
    quint32 readerCode = FIRST_CODE; // the next code of the one who unpacks, who is one step behind
    bool isFirst = true;             // since the table was cleared
    quint64 bits = 0;
    unsigned bitCount = 0;
    std::vector<quint8> out;
    // To see when the table does not fit any more
    quint64 readSize = 0;
    quint64 packedSize = 0;
    quint64 nextCheck = 0;
    double bestRatio = 0;
};

}
