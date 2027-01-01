#pragma once

#include "NBitSpan.h"
#include "NSampleSource.h"

namespace NoAdZip
{

// What a decoder of AAC has to know before the first packet
struct NAacSetup
{
    enum NProfile : quint8
    {
        MAIN = 1,
        LOW = 2, // what almost all files use
        LONG_PREDICTION = 4,
        REPLICATION = 5, // makes the high tones from the low ones
        STEREO_PARTS = 29
    };
    enum NElement : quint8
    {
        SINGLE = 0,
        PAIR = 1,
        COUPLED = 2,
        DEEP = 3,
        DATA = 4,
        LAYOUT = 5,
        FILL = 6,
        END = 7
    };
    // An element of each packet, and where its channels go in a WAV file
    struct NPlace
    {
        NElement element = SINGLE;
        quint8 number = 0;
        bool hasNumber = false; // false for the usual layouts, where only the order counts
        std::array<quint8, 2> channels{};
    };

    quint8 profile = LOW;
    quint8 rateIndex = 0;
    bool keepsRate = false;     // the rate does not double when high tones are made
    std::vector<NPlace> places; // empty if the first packet has them
    unsigned channelCount = 0;
    quint32 speakers = 0;

    // The setup of an MP4 file. Throws UNSUPPORTED, or DAMAGED.
    [[nodiscard]] static NAacSetup Read(std::span<const quint8> data);
    // Sets the places for one of the usual layouts. Throws UNSUPPORTED.
    void SetLayout(unsigned number);
    // Reads the places that a file has described itself.
    void ReadLayout(NBitSpan& bits);
    [[nodiscard]] quint32 GetRate() const;

private:
    struct NPart
    {
        NElement element = SINGLE;
        std::array<quint32, 2> speakers{};
        quint8 number = 0;
        bool hasNumber = false;
    };

    void SetParts(std::span<const NPart> parts);
};

}
