#pragma once

#include "NLzmaDecoder.h"

namespace NoAdZip
{

// lzip files. Files made of several joined members are supported.
class NLzipDecoder final : public NByteSource
{
public:
    static constexpr quint32 MAGIC = 0x50495A4C; // "LZIP"

    explicit NLzipDecoder(NInputPtr input);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    // Returns false after the last member.
    bool StartMember();
    void FinishMember();

    NInputPtr input;
    std::unique_ptr<NLzmaDecoder> lzma;
    quint32 crc = 0;
    quint64 size = 0;
    quint64 memberStart = 0;
    bool isFirstMember = true;
    bool isFinished = false;
};

}
