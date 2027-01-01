#pragma once

#include "NByteSink.h"
#include "NMsbBitWriter.h"
#include "NPackLevel.h"
#include "NSampleSource.h"

namespace NoAdZip
{

// Packs sound in the way of Shorten. The blocks depend on the ones before them, so this is one long stream.
class NShortenPacker final
{
public:
    static constexpr unsigned MAX_CHANNELS = 64;
    static constexpr unsigned MAX_BITS = 16;

    NShortenPacker(const NSoundFormat& format, NPackLevel level, NByteSink& sink);

    [[nodiscard]] size_t GetBlockSize() const; // samples of each channel
    // Adds bytes that are no samples, such as the start of a WAV file.
    void AddText(const QByteArray& text);
    // samples: one block, or less at the end of the sound
    void AddBlock(std::span<const qint32> samples);
    void Finish();

private:
    struct NChannel
    {
        std::vector<qint32> samples; // some of the last block, and then the current one
        std::array<qint32, 4> means{};
    };
    // One way to store a block
    struct NPlan
    {
        quint32 command = 0;
        std::vector<qint32> factors;
        std::vector<quint32> numbers;
        unsigned bits = 0;
        quint64 cost = 0;
    };

    void WriteNumber(quint32 number, unsigned size);
    void WriteSigned(qint32 number, unsigned size);
    void WriteLong(quint32 number);
    void AddChannel(NChannel& channel);
    [[nodiscard]] static NPlan MakePlan(quint32 command, std::vector<qint32> factors, std::vector<quint32> numbers);
    void TryFactors(std::span<const qint32> samples, qint32 mean, NPlan& best) const;
    void Flush();

    NByteSink& sink;
    NMsbBitWriter bits;
    qint32 zero;
    size_t maxOrder;
    size_t blockSize;
    size_t pastCount;
    std::vector<NChannel> channels;
    std::vector<double> window;
    quint64 written = 0;
};

}
