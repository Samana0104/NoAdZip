#pragma once

#include <QByteArray>

#include "NLsbHuffmanTable.h"
#include "NWindowDecoder.h"

namespace NoAdZip
{

// Brotli (RFC 7932)
class NBrotliDecoder final : public NWindowDecoder
{
public:
    explicit NBrotliDecoder(NInputPtr input);

protected:
    void Decode() override;

private:
    enum class NState
    {
        BLOCK_HEADER,
        STORED,
        COMMAND,
        LITERALS,
        DISTANCE,
        COPY
    };
    enum class NContextMode : quint8
    {
        LOW_BITS = 0,
        HIGH_BITS = 1,
        TEXT = 2,
        SIGNED = 3
    };

    // Literals, commands, and distances can each switch between several sets of codes.
    struct NSwitch
    {
        size_t typeCount = 1;
        size_t type = 0;
        size_t previousType = 1;
        quint32 left = 0; // symbols until the next switch
        NLsbHuffmanTable typeCodes;
        NLsbHuffmanTable countCodes;
    };

    [[nodiscard]] unsigned ReadWindowBits();
    void ReadBlockHeader();
    void ReadCodes();
    void ReadTable(NLsbHuffmanTable& table, size_t symbolCount);
    void ReadSimpleTable(NLsbHuffmanTable& table, size_t symbolCount);
    void ReadComplexTable(NLsbHuffmanTable& table, size_t symbolCount, size_t skipped);
    void ReadSwitch(NSwitch& target);
    void ReadContextMap(std::vector<quint8>& map, size_t& tableCount);
    [[nodiscard]] size_t ReadCount();
    [[nodiscard]] quint32 ReadSwitchSize(const NSwitch& target);
    void NextType(NSwitch& target);

    void ReadCommand();
    void DecodeLiterals();
    void ReadDistance();
    [[nodiscard]] size_t GetNearDistance(quint32 symbol) const;
    void WriteWord(size_t wordId);
    void Count(size_t size); // of the bytes that were written

    NInputPtr input;
    NLsbBitReader bits;
    const QByteArray dictionary;
    size_t windowSize = 0;
    quint64 produced = 0;
    NState state = NState::BLOCK_HEADER;
    bool isLastBlock = false;
    size_t blockLeft = 0; // bytes

    NSwitch literalSwitch;
    NSwitch commandSwitch;
    NSwitch distanceSwitch;
    std::vector<NContextMode> literalModes;
    std::vector<quint8> literalMap;
    std::vector<quint8> distanceMap;
    std::vector<NLsbHuffmanTable> literalTables;
    std::vector<NLsbHuffmanTable> commandTables;
    std::vector<NLsbHuffmanTable> distanceTables;
    unsigned postfixBits = 0;
    quint32 directCount = 0;

    size_t insertLeft = 0;
    size_t copyLeft = 0;
    size_t distance = 0;
    bool isSameDistance = false;
    std::array<size_t, 4> distances{ 4, 11, 15, 16 }; // the newest first
};

}
