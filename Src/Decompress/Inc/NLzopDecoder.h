#pragma once

#include <QByteArray>
#include <QDateTime>

#include "NInputBuffer.h"

namespace NoAdZip
{

struct NLzopHeader
{
    QByteArray fileName;
    QDateTime modified;
    quint32 flags = 0;
};

// Files of the program lzop (.lzo). Joined files are supported.
class NLzopDecoder final : public NByteSource
{
public:
    static constexpr quint32 MAGIC = 0x4F5A4C89; // the first four bytes

    explicit NLzopDecoder(NInputPtr input);

    [[nodiscard]] static NLzopHeader ReadHeader(NInputBuffer& input);
    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    // Returns false at the end of the data.
    [[nodiscard]] bool ReadBlock();

    NInputPtr input;
    std::optional<NLzopHeader> header;
    std::vector<quint8> packed;
    std::vector<quint8> block;
    size_t readPos = 0;
};

}
