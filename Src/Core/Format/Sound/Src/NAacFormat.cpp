#include "NAacFormat.h"

#include <QFileInfo>

#include "NAacSound.h"
#include "NAacTables.h"

namespace NoAdZip
{

namespace
{

constexpr size_t HEAD_SIZE = 7;

// The head in front of each packet
struct NHead
{
    quint8 profile = 0;
    quint8 rateIndex = 0;
    quint8 layout = 0;
    size_t headSize = HEAD_SIZE;
    size_t size = 0; // with the head

    [[nodiscard]] static std::optional<NHead> Read(const QByteArray& data)
    {
        constexpr quint32 MARK = 0xFFF;
        constexpr size_t CRC_SIZE = 2;
        NBitSpan bits({ reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) });
        const bool isMarked = bits.Read(12) == MARK;
        bits.Skip(1);
        const quint32 layer = bits.Read(2);
        NHead head;
        head.headSize += bits.ReadFlag() ? 0 : CRC_SIZE;
        head.profile = static_cast<quint8>(bits.Read(2) + 1);
        head.rateIndex = static_cast<quint8>(bits.Read(4));
        bits.Skip(1);
        head.layout = static_cast<quint8>(bits.Read(3));
        bits.Skip(4);
        head.size = bits.Read(13);
        const bool isValid = isMarked && layer == 0 && head.rateIndex < NAacTables::RATE_COUNT && head.size > head.headSize && !bits.IsPastEnd();
        return isValid ? std::optional(head) : std::nullopt;
    }

    [[nodiscard]] bool IsSameStream(const NHead& other) const
    {
        return this->profile == other.profile && this->rateIndex == other.rateIndex && this->layout == other.layout;
    }
};

[[nodiscard]] std::optional<NHead> ReadHead(const NFileReader& file, quint64 offset)
{
    const std::optional<NHead> head = NHead::Read(file.Peek(offset, HEAD_SIZE));
    return head;
}

}

QStringList NAacFormat::GetSuffixes() const
{
    return { QStringLiteral("aac"), QStringLiteral("adts") };
}

bool NAacFormat::IsMatch(const NFileReader& file) const
{
    constexpr quint64 MAX_GAP = 4 * 1024; // in files that were cut from a stream
    NSoundTags tags;
    const quint64 start = file.Peek(0, 3) == "ID3" ? tags.ReadStart(file) : 0;
    const bool hasName = GetSuffixes().contains(QFileInfo(file.GetPath()).suffix(), Qt::CaseInsensitive);
    bool isMatch = false;
    for(quint64 pos = start; pos <= start + (hasName ? MAX_GAP : 0) && !isMatch; pos++)
    {
        const std::optional<NHead> head = ReadHead(file, pos);
        if(head)
        {
            const quint64 next = pos + head->size;
            const std::optional<NHead> follower = ReadHead(file, next);
            isMatch = next == file.GetSize() || (follower && follower->IsSameStream(*head)) || file.Peek(next, 3) == "TAG";
        }
    }
    return isMatch;
}

NAudioContent NAacFormat::ReadContent(const NFileReaderPtr& file) const
{
    constexpr size_t BUFFER_SIZE = 1024 * 1024;
    NAudioContent content;
    content.codec = QStringLiteral("AAC");
    quint64 pos = content.tags.ReadStart(*file);
    const quint64 end = content.tags.ReadEnd(*file);
    std::optional<NHead> first;
    std::vector<NExtent> packets;
    QByteArray buffer;
    quint64 bufferStart = 0;
    std::optional<quint64> expected; // where the next packet should be
    while(pos + HEAD_SIZE <= end)
    {
        if(pos < bufferStart || pos + HEAD_SIZE > bufferStart + static_cast<quint64>(buffer.size()))
        {
            buffer = file->Peek(pos, BUFFER_SIZE);
            bufferStart = pos;
        }
        const std::optional<NHead> head = NHead::Read(buffer.mid(static_cast<qsizetype>(pos - bufferStart), HEAD_SIZE));
        bool isFrame = head && (!first || head->IsSameStream(*first));
        if(isFrame && expected != pos && pos + head->size < end)
        {
            // Behind damaged data, the next packet has to be there too.
            const std::optional<NHead> follower = ReadHead(*file, pos + head->size);
            isFrame = follower && follower->IsSameStream(*head);
        }
        if(!isFrame)
        {
            pos++;
            continue;
        }
        first = first ? first : head;
        if(pos + head->size <= end)
        {
            packets.push_back({ pos + head->headSize, head->size - head->headSize });
        }
        pos += head->size;
        expected = pos;
    }
    if(!first || packets.empty())
    {
        ThrowDamaged();
    }
    NAacSetup setup;
    setup.profile = first->profile;
    setup.rateIndex = first->rateIndex;
    if(setup.profile != NAacSetup::LOW && setup.profile != NAacSetup::MAIN && setup.profile != NAacSetup::LONG_PREDICTION)
    {
        ThrowUnsupported(QStringLiteral("AAC %1").arg(setup.profile));
    }
    if(first->layout > 0)
    {
        setup.SetLayout(first->layout);
    }
    content.sound = NAacSound::Make(file, setup, std::move(packets), {});
    return content;
}

}
