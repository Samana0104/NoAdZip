#include "NWavpackFormat.h"

#include <QtEndian>

#include "NWavpackBlock.h"

namespace NoAdZip
{

namespace
{

using NHead = NWavpackBlock::NHead;

// The blocks for the same time. Each has one or two channels.
struct NGroup
{
    std::vector<NExtent> blocks;
    quint32 count = 0; // of samples
    unsigned channels = 0;
};

[[nodiscard]] quint32 GetRate(quint32 flags)
{
    constexpr quint32 START = 23;
    const quint32 index = flags >> START & 0x0F;
    return index < NWavpackBlock::RATES.size() ? NWavpackBlock::RATES[index] : 0; // another part has it
}

// Finds all blocks. empty: the ones without samples, which hold texts
[[nodiscard]] std::vector<NGroup> ReadGroups(const NFileReader& file, quint64 pos, quint64 end, std::vector<NExtent>& empty)
{
    std::vector<NGroup> groups;
    bool isOpen = false;
    while(pos < end)
    {
        const std::optional<NHead> head = NWavpackBlock::ReadHead(file.Peek(pos, static_cast<size_t>(NWavpackBlock::HEAD_SIZE)));
        if(!head)
        {
            break; // the rest is damaged, or something else
        }
        const NExtent block{ pos, head->size };
        if(head->count == 0)
        {
            empty.push_back(block);
        }
        else
        {
            if((head->flags & NWavpackBlock::IS_FIRST) != 0 || !isOpen)
            {
                groups.push_back({ {}, head->count, 0 });
            }
            NGroup& group = groups.back();
            if(head->count != group.count)
            {
                ThrowDamaged();
            }
            group.blocks.push_back(block);
            group.channels += head->GetChannels();
            constexpr unsigned MAX_CHANNELS = 64;
            if(group.channels > MAX_CHANNELS)
            {
                ThrowUnsupported(QStringLiteral("WavPack"));
            }
            isOpen = (head->flags & NWavpackBlock::IS_LAST) == 0;
        }
        pos += head->size;
    }
    if(isOpen && groups.size() > 1)
    {
        groups.pop_back(); // the file was cut
    }
    return groups;
}

void Unpack(const NFileReader& file, const NGroup& group, NSampleSource::NSamples& out)
{
    if(group.count == 0)
    {
        return;
    }
    const size_t start = out.size();
    out.resize(start + size_t{ group.count } * group.channels);
    size_t firstChannel = 0;
    for(const NExtent& extent : group.blocks)
    {
        const NSampleSource::NSamples samples = NWavpackBlock::Unpack(file.ReadBlock(extent.offset, extent.size));
        const size_t width = samples.size() / group.count;
        if(firstChannel + width > group.channels)
        {
            ThrowDamaged();
        }
        for(size_t index = 0; index < samples.size(); index++)
        {
            out[start + index / width * group.channels + firstChannel + index % width] = samples[index];
        }
        firstChannel += width;
    }
}

[[nodiscard]] quint32 ReadSpeakers(const QByteArray& data)
{
    constexpr qsizetype LONG_SIZE = 6;
    const QByteArray mask = data.mid(data.size() >= LONG_SIZE ? 3 : 1, 4);
    quint32 speakers = 0;
    for(qsizetype index = 0; index < mask.size(); index++)
    {
        speakers |= static_cast<quint32>(static_cast<quint8>(mask.at(index))) << (index * 8);
    }
    return speakers;
}

}

QStringList NWavpackFormat::GetSuffixes() const
{
    return { QStringLiteral("wv") };
}

bool NWavpackFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NWavpackBlock::ReadHead(file.Peek(0, static_cast<size_t>(NWavpackBlock::HEAD_SIZE))).has_value();
    return isMatch;
}

NAudioContent NWavpackFormat::ReadContent(const NFileReaderPtr& file) const
{
    NAudioContent content;
    const quint64 end = content.tags.ReadEnd(*file);
    std::vector<NExtent> empty;
    std::vector<NGroup> groups = ReadGroups(*file, 0, end, empty);
    if(groups.empty() && !empty.empty())
    {
        constexpr size_t MAX_BLOCKS = 32;
        NGroup& group = groups.emplace_back(); // no sound at all
        for(const NExtent& block : std::span(empty).first(std::min(empty.size(), MAX_BLOCKS)))
        {
            group.blocks.push_back(block);
            group.channels += NWavpackBlock::ReadHead(file->Peek(block.offset, static_cast<size_t>(NWavpackBlock::HEAD_SIZE))).value_or(NHead()).GetChannels();
        }
    }
    if(groups.empty())
    {
        ThrowDamaged();
    }
    const QByteArray first = file->ReadBlock(groups.front().blocks.front().offset, groups.front().blocks.front().size);
    const NHead head = NWavpackBlock::ReadHead(first).value_or(NHead());
    NSoundFormat format;
    format.rate = GetRate(head.flags);
    format.channels = groups.front().channels;
    format.isDsd = (head.flags & NWavpackBlock::IS_DSD) != 0;
    format.isFloat = (head.flags & NWavpackBlock::IS_FLOAT) != 0;
    format.bits = format.isDsd ? 8 : format.isFloat ? 32
                                                    : ((head.flags & NWavpackBlock::SAMPLE_SIZE_MASK) + 1) * 8;
    QByteArray wavHead;
    QByteArray wavTail;
    int dsdSpeed = 0; // the rate doubles this often
    const auto readParts = [&](const QByteArray& block)
    {
        for(const NWavpackBlock::NPart& part : NWavpackBlock::ReadParts(block))
        {
            if(part.kind == NWavpackBlock::RATE && part.data.size() >= 3)
            {
                format.rate = qFromLittleEndian<quint32>(part.data.leftJustified(4, '\0').constData());
            }
            else if(part.kind == NWavpackBlock::CHANNELS)
            {
                format.speakers = ReadSpeakers(part.data);
            }
            else if(part.kind == NWavpackBlock::DSD && !part.data.isEmpty())
            {
                dsdSpeed = part.data.at(0);
            }
            else if(part.kind == NWavpackBlock::WAV_HEAD)
            {
                wavHead = part.data;
            }
            else if(part.kind == NWavpackBlock::WAV_TAIL)
            {
                wavTail = part.data;
            }
        }
    };
    readParts(first);
    constexpr size_t MAX_EMPTY = 64;
    for(const NExtent& block : std::span(empty).first(std::min(empty.size(), MAX_EMPTY)))
    {
        if(block.size <= end - block.offset)
        {
            readParts(file->ReadBlock(block.offset, block.size));
        }
    }
    constexpr int MAX_SPEED = 8;
    if(format.rate == 0 || dsdSpeed < 0 || dsdSpeed > MAX_SPEED)
    {
        ThrowDamaged();
    }

    std::vector<quint32> counts;
    quint64 total = 0;
    for(const NGroup& group : groups)
    {
        if(group.channels != format.channels)
        {
            ThrowDamaged();
        }
        counts.push_back(group.count);
        total += group.count;
    }
    total = head.total.value_or(total);
    const auto open = [file, format, counts, groups = std::move(groups)]
    {
        NSourcePtr source = NSoundFiles::OpenBlocks(format, counts, [file, groups](size_t index, NSampleSource::NSamples& out)
                                                    {
                                                        Unpack(*file, groups[index], out);
                                                    });
        return source;
    };
    if(format.isDsd)
    {
        content.dsd = NDsdSound{ (format.rate << dsdSpeed) * 8, format.channels, total, [open, channels = format.channels](quint64 start)
                                 {
                                     NSourcePtr source = open();
                                     source->Skip(start * channels);
                                     return source;
                                 } };
    }
    else
    {
        // Other files than WAV could have been packed too.
        const bool isWav = wavHead.startsWith("RIFF") || wavHead.startsWith("RF64");
        content.sound = NSound{ format, total, open, 0, isWav ? wavHead : QByteArray(), isWav ? wavTail : QByteArray() };
    }
    return content;
}

}
