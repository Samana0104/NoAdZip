#pragma once

#include "NByteSource.h"
#include "NMsbBitReader.h"

namespace NoAdZip
{

// Unpacks files of Shorten (.shn). The result is the whole WAV or AIFF file that was packed.
class NShortenDecoder final : public NByteSource
{
public:
    static constexpr quint64 HEAD_SIZE = 5; // the mark and the version

    // source: the whole file. Throws DAMAGED, or UNSUPPORTED for the sound of telephones.
    explicit NShortenDecoder(NSourcePtr source);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    struct NChannel
    {
        std::vector<qint32> samples; // some of the last block, and then the current one
        std::vector<qint32> means;   // of the last blocks
    };

    [[nodiscard]] quint32 ReadNumber(unsigned size);
    [[nodiscard]] qint32 ReadSigned(unsigned size);
    // Reads the size of the number first.
    [[nodiscard]] quint32 ReadLong();
    void ReadHead();
    // Does one command, which may add to the buffer. Returns false at the end.
    [[nodiscard]] bool ReadCommand();
    void ReadBlock(quint32 kind);
    void ReadPredicted(std::vector<qint32>& samples, qint32 mean, unsigned size);
    [[nodiscard]] qint32 GetMean(const NChannel& channel) const;
    void Store();

    NInputPtr input;
    NMsbBitReader bits;
    int version = 0;
    size_t sampleSize = 2;
    bool isBigEndian = false;
    qint32 zero = 0; // for samples without a sign
    std::vector<NChannel> channels;
    size_t channel = 0; // the next one
    size_t blockSize = 0;
    size_t pastCount = 0;
    quint32 maxOrder = 0;
    bool hasMeans = true;
    unsigned shift = 0; // zero bits at the end of all samples
    std::vector<quint8> buffer;
    size_t position = 0;
    bool isAtEnd = false;
};

}
