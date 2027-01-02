#pragma once

#include "NMsbBitReader.h"

namespace NoAdZip
{

// The best method of StuffIt 5 (15): sorted blocks as in bzip2, but with an arithmetic coder
class NArsenicDecoder final : public NByteSource
{
public:
    explicit NArsenicDecoder(NInputPtr input);

    // Throws CHECKSUM at the end if the data is wrong.
    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    // How often each symbol appeared
    class NModel final
    {
    public:
        NModel(quint32 first, size_t count, quint32 step, quint32 limit);

        void Reset();

        quint32 first;
        quint32 step;
        quint32 limit;
        quint32 total = 0;
        std::vector<quint32> counts;
    };

    [[nodiscard]] quint32 ReadSymbol(NModel& model);
    [[nodiscard]] quint32 ReadBits(unsigned count);
    void ReadBlock();
    void FillBlock(size_t count, quint8 byte);
    [[nodiscard]] quint8 TakeByte();

    NInputPtr input;
    NMsbBitReader bits;
    quint32 range;
    quint32 code = 0;
    NModel bitModel;
    NModel kindModel;
    std::vector<NModel> placeModels;
    unsigned blockBits = 0;
    bool isLast = false;
    bool isChecked = false;
    quint32 crc = 0;

    std::vector<quint8> block;
    std::vector<quint32> order; // where the next byte of each byte is
    size_t left = 0;            // bytes of the block that are not read yet
    quint32 place = 0;
    bool isRandom = false;
    size_t gap = 0; // the number of the current gap
    size_t gapLeft = 0;
    // Four equal bytes are followed by the number of more.
    quint8 lastByte = 0;
    int equalCount = 0;
    unsigned repeat = 0;
};

}
