#include "NVorbisHeads.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NOggPages.h"
#include "NVectorSink.h"

namespace NoAdZip
{

std::vector<quint8> NVorbisHeads::MakeHead(const NOptions& options)
{
    constexpr quint32 BYTE_BITS = 8;
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("\x01vorbis"));
    head.AddLe(quint32{ 0 }); // the version
    head.AddU8(static_cast<quint8>(options.channels));
    head.AddLe(options.rate);
    head.AddLe(quint32{ 0 }); // the highest bit rate
    head.AddLe(options.byteRate * BYTE_BITS);
    head.AddLe(quint32{ 0 }); // the lowest one
    head.AddU8(static_cast<quint8>(options.shortBits | options.longBits << 4));
    head.AddU8(1);
    return head.GetBytes();
}

std::vector<quint8> NVorbisHeads::MakeTexts()
{
    NByteBuilder texts;
    texts.AddBytes(QByteArrayLiteral("\x03vorbis"));
    texts.AddLe(quint32{ 0 }); // the name of the program
    texts.AddLe(quint32{ 0 }); // the number of texts
    texts.AddU8(1);
    return texts.GetBytes();
}

std::vector<quint8> NVorbisHeads::MakeOpusTexts()
{
    NByteBuilder texts;
    texts.AddBytes(QByteArrayLiteral("OpusTags"));
    texts.AddLe(quint32{ 0 });
    texts.AddLe(quint32{ 0 });
    return texts.GetBytes();
}

QByteArray NVorbisHeads::MakeFile(const std::vector<std::vector<quint8>>& heads, const std::vector<quint32>& counts, quint64 end, const NGetPacket& getPacket)
{
    if(heads.empty() || counts.empty())
    {
        ThrowDamaged();
    }
    NVectorSink sink;
    NOggPages pages(sink);
    for(size_t index = 0; index < heads.size(); index++)
    {
        pages.Add(heads[index], 0);
        if(index == 0)
        {
            pages.EndPage(); // The first packet is alone in its page.
        }
    }
    pages.EndPage();
    quint64 position = 0;
    for(size_t index = 0; index < counts.size() && position < end; index++)
    {
        position += counts[index];
        if(position >= end)
        {
            pages.EndPage(); // Some players only cut the last packet if it has a page of its own.
        }
        pages.Add(getPacket(index), std::min(position, end));
    }
    pages.Finish(std::min(position, end));
    const std::vector<quint8>& bytes = sink.GetBytes();
    return { reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()) };
}

}
