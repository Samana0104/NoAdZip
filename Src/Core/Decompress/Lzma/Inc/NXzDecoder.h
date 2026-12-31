#pragma once

#include <QByteArray>
#include <QCryptographicHash>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

// xz files. Files made of several joined streams are supported.
class NXzDecoder final : public NByteSource
{
public:
    explicit NXzDecoder(NInputPtr input);
    // Reads a single block from the middle of a file. flags: from the header of the stream
    NXzDecoder(NInputPtr input, const QByteArray& flags);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

    // The first bytes of a stream
    [[nodiscard]] static QByteArray GetMagic();
    // Reads a number that is stored with 7 bits in each byte.
    [[nodiscard]] static quint64 ReadNumber(NByteParser& parser);

private:
    // The kind of checksum after each block, as stored in the file
    enum class NCheckKind : quint8
    {
        NONE = 0,
        CRC32 = 1,
        CRC64 = 4,
        SHA256 = 10
    };

    // Returns false after the last stream.
    bool StartStream();
    // Returns false when the index comes instead of a block.
    bool StartBlock();
    void SetFlags(const QByteArray& flags);
    void FinishBlock();
    void FinishStream();
    void UpdateCheck(const quint8* data, size_t size);

    NInputPtr input;
    NSourcePtr block; // the decoder of the current block, with its filters
    bool isInStream = false;
    bool isFirstStream = true;
    bool isFinished = false;
    bool isSingleBlock = false;
    QByteArray streamFlags;
    NCheckKind checkKind = NCheckKind::NONE;
    size_t checkSize = 0;
    quint64 crc = 0;
    QCryptographicHash sha256{ QCryptographicHash::Sha256 };
    quint64 blockCount = 0;
    quint64 blockStart = 0; // offset of the packed data
    quint64 blockSize = 0;
    std::optional<quint64> expectedPackedSize;
    std::optional<quint64> expectedSize;
};

}
