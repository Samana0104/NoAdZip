#pragma once

#include <QHash>

#include "NJbig2Codes.h"
#include "NJbig2Regions.h"

namespace NoAdZip
{

// JBIG2, with which scanners store pages of text: each letter is stored once and then put where it appears.
class NJbig2Decoder final
{
public:
    // The size of the page, if the data does not say it
    NJbig2Decoder(quint32 width, quint32 height);

    // Reads a part of a picture. PDF files store the letters that several pages share in a part of its own.
    void Read(std::span<const quint8> data);
    [[nodiscard]] const NBitPicture& GetPage() const;

private:
    using NPicturePtr = std::shared_ptr<const NBitPicture>;
    using NPictures = std::vector<NPicturePtr>;

    struct NSegment
    {
        quint32 number = 0;
        quint8 type = 0;
        std::vector<quint32> links;
        NPictures symbols; // letters or patterns
        std::shared_ptr<const NJbig2Codes> codes;
        NPicturePtr region; // for a later change
        NJbig2Regions::NContexts pointContexts;
        NJbig2Regions::NContexts changeContexts;
    };
    using NSegmentPtr = std::shared_ptr<NSegment>;

    struct NRegion
    {
        quint32 width = 0;
        quint32 height = 0;
        quint32 x = 0;
        quint32 y = 0;
        NBitPicture::NMix mix = NBitPicture::NMix::OR;
    };

    // The numbers about letters, for each of which the arithmetic decoder learns on its own
    struct NTextNumbers
    {
        NMqNumbers line;
        NMqNumbers first;
        NMqNumbers step;
        NMqNumbers strip;
        NMqNumbers isChanged;
        std::array<NMqNumbers, 4> changes; // width, height, x, y
        NJbig2Regions::NContexts symbol;
    };

    struct NText
    {
        bool isHuffman = false;
        bool isChanged = false; // letters can be different from those in the list
        quint32 width = 0;
        quint32 height = 0;
        quint32 count = 0;
        unsigned stripBits = 0;
        unsigned corner = 1; // of a letter that its place means
        bool isTurned = false;
        NBitPicture::NMix mix = NBitPicture::NMix::OR;
        quint8 fill = 0;
        qint64 offset = 0;
        unsigned layout = 0;
        NJbig2Regions::NPlaces places{};
        unsigned symbolBits = 0;
        const NPictures* symbols = nullptr;
        const NJbig2Codes* symbolCodes = nullptr;
        const NJbig2Codes* first = nullptr;
        const NJbig2Codes* step = nullptr;
        const NJbig2Codes* line = nullptr;
        std::array<const NJbig2Codes*, 4> changes{};
        const NJbig2Codes* changeSize = nullptr;
    };

    // Either the arithmetic decoder or bits with Huffman codes
    struct NInput
    {
        NMqDecoder* arithmetic = nullptr;
        NJbig2Bits* bits = nullptr;
    };

    [[nodiscard]] size_t ReadSegment(std::span<const quint8> data);
    void ReadContent(NSegment& segment, std::span<const quint8> data);
    void ReadPage(std::span<const quint8> data);
    void ReadSymbols(NSegment& segment, NJbig2Bits& head);
    void ReadText(NSegment& segment, NJbig2Bits& head);
    void ReadPatterns(NSegment& segment, NJbig2Bits& head);
    void ReadHalftone(NSegment& segment, NJbig2Bits& head);
    void ReadPoints(NSegment& segment, NJbig2Bits& head);
    void ReadChanges(NSegment& segment, NJbig2Bits& head);
    [[nodiscard]] NBitPicture DrawText(const NText& text, NTextNumbers& numbers, NJbig2Regions::NContexts& changeContexts, const NInput& input);
    [[nodiscard]] NPicturePtr ReadChanged(const NText& text, NTextNumbers& numbers, NJbig2Regions::NContexts& changeContexts, const NInput& input, const NPicturePtr& symbol);
    void Finish(NSegment& segment, const NRegion& region, NBitPicture picture);
    [[nodiscard]] static NRegion ReadRegion(NJbig2Bits& head);
    [[nodiscard]] static NJbig2Regions::NPlaces ReadPlaces(NJbig2Bits& head, size_t count);
    [[nodiscard]] static std::vector<NJbig2Codes::NLine> ReadSymbolCodes(NJbig2Bits& bits, size_t count);
    // The letters, patterns, or codes of the segments that this one names
    [[nodiscard]] NPictures GetSymbols(const NSegment& segment) const;
    [[nodiscard]] const NJbig2Codes& GetCodes(const NSegment& segment, size_t& next) const;
    void CountWork(const NBitPicture& picture);

    quint32 width;
    quint32 height;
    NBitPicture page;
    bool hasPage = false;
    QHash<quint32, NSegmentPtr> segments;
    quint64 work = 0; // the points drawn so far
};

}
