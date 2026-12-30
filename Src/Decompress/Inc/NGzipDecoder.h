#pragma once

#include <QByteArray>
#include <QDateTime>

#include "NInflateDecoder.h"

namespace NoAdZip
{

struct NGzipHeader
{
    QByteArray fileName; // often empty
    QDateTime modified;
};

// gzip files (RFC 1952). Files made of several joined members are supported.
class NGzipDecoder final : public NByteSource
{
public:
    explicit NGzipDecoder(NInputPtr input);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

    // Reads the header of a member. Throws DAMAGED if there is none.
    [[nodiscard]] static NGzipHeader ReadHeader(NInputBuffer& input);

private:
    // Checks the end of the current member and starts the next one. Returns false after the last one.
    bool StartNextMember();

    NInputPtr input;
    NInflateDecoder inflate;
    quint32 crc = 0;
    quint32 size = 0;
    bool isStarted = false;
    bool isFinished = false;
};

}
