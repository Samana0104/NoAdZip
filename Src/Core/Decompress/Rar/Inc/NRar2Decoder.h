#pragma once

#include "NHuffmanTable.h"
#include "NRarAudio.h"
#include "NRarDecoder.h"

namespace NoAdZip
{

// The method of RAR 2: matches with Huffman codes, or a predictor for sound
class NRar2Decoder final : public NRarDecoder
{
public:
    explicit NRar2Decoder(quint64 windowSize);

protected:
    void OnFileStart() override;
    void DecodeUntil(size_t stopPos) override;
    void OnFileEnd() override;

private:
    static constexpr size_t CODE_SYMBOLS = 298;
    static constexpr size_t DISTANCE_SYMBOLS = 48;
    static constexpr size_t LENGTH_SYMBOLS = 28;
    static constexpr size_t AUDIO_SYMBOLS = 257;
    static constexpr size_t MAX_CHANNELS = 4;
    static constexpr unsigned MAX_CODE_BITS = 15;

    void ReadTables();
    void DecodeAudio(size_t stopPos);
    void DecodeMatches(size_t stopPos);
    void Copy(size_t distance, size_t length);

    bool hasTables = false;
    bool isAudio = false;
    std::array<quint8, AUDIO_SYMBOLS * MAX_CHANNELS> lengths{};
    NHuffmanTable<CODE_SYMBOLS, 11, MAX_CODE_BITS> codeTable;
    NHuffmanTable<DISTANCE_SYMBOLS, 9, MAX_CODE_BITS> distanceTable;
    NHuffmanTable<LENGTH_SYMBOLS, 9, MAX_CODE_BITS> lengthTable;
    std::array<size_t, 4> lastDistances{};
    size_t distanceIndex = 0; // of the oldest one
    size_t lastLength = 0;

    struct NChannel
    {
        NHuffmanTable<AUDIO_SYMBOLS, 10, MAX_CODE_BITS> table;
        NRarAudio<5> audio;
        quint32 count = 0;
    };
    std::array<NChannel, MAX_CHANNELS> channels;
    size_t channelCount = 1;
    size_t channel = 0;
    int otherDelta = 0; // the last difference in the channel before
};

}
