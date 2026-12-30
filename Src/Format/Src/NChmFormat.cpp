#include "NChmFormat.h"

#include <QtEndian>

#include "NBlockSource.h"
#include "NByteParser.h"
#include "NFileSource.h"
#include "NLzxSource.h"
#include "NPackedReader.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 0x60;
constexpr quint64 PACKED_SECTION = 1;

struct NChmItem
{
    QString path;
    quint64 section = 0; // 0 is not packed
    quint64 offset = 0;
    quint64 size = 0;
};

// The packed section. The decoder starts over after each interval.
struct NChmContent
{
    quint64 size = 0; // of the unpacked data
    quint64 interval = 0;
    unsigned windowBits = 0;
    std::vector<quint64> offsets; // of the packed intervals in the file, and the end of the last one
};

// Numbers in the directory have 7 bits in each byte, the highest first.
quint64 ReadNumber(NByteParser& parser)
{
    constexpr quint64 MAX_VALUE = std::numeric_limits<quint64>::max() >> 8;
    quint64 value = 0;
    quint8 byte = 0x80;
    while((byte & 0x80) != 0)
    {
        if(value > MAX_VALUE)
        {
            ThrowDamaged();
        }
        byte = parser.ReadU8();
        value = (value << 7) | (byte & 0x7F);
    }
    return value;
}

std::vector<NChmItem> ReadDirectory(const NFileReader& file, quint64 offset)
{
    constexpr quint64 DIRECTORY_HEADER_SIZE = 0x54;
    constexpr quint64 CHUNK_HEADER_SIZE = 0x14;
    constexpr quint32 MAX_CHUNK_SIZE = 1024 * 1024;
    NByteParser header(file.ReadBlock(offset, DIRECTORY_HEADER_SIZE));
    if(header.ReadBytes(4) != QByteArrayView("ITSP"))
    {
        ThrowDamaged();
    }
    header.Skip(sizeof(quint32));
    const quint32 headerSize = header.ReadLe32();
    header.Skip(sizeof(quint32));
    const quint32 chunkSize = header.ReadLe32();
    constexpr quint64 COUNT_OFFSET = 0x2C;
    header.Seek(COUNT_OFFSET);
    const quint32 chunkCount = header.ReadLe32();
    if(chunkSize <= CHUNK_HEADER_SIZE || chunkSize > MAX_CHUNK_SIZE)
    {
        ThrowDamaged();
    }

    std::vector<NChmItem> items;
    for(quint64 index = 0; index < chunkCount; index++)
    {
        NByteParser chunk(file.ReadBlock(offset + headerSize + index * chunkSize, chunkSize));
        if(chunk.ReadBytes(4) != QByteArrayView("PMGL"))
        {
            continue; // an index, which only makes searching faster
        }
        const quint32 freeSize = chunk.ReadLe32();
        if(freeSize > chunkSize - CHUNK_HEADER_SIZE)
        {
            ThrowDamaged();
        }
        chunk.Seek(CHUNK_HEADER_SIZE);
        while(chunk.GetPos() < chunkSize - freeSize)
        {
            NChmItem item;
            item.path = QString::fromUtf8(chunk.ReadBytes(ReadNumber(chunk)));
            item.section = ReadNumber(chunk);
            item.offset = ReadNumber(chunk);
            item.size = ReadNumber(chunk);
            items.push_back(std::move(item));
        }
    }
    return items;
}

NChmContent ReadContent(const NFileReader& file, const std::vector<NChmItem>& items, quint64 dataOffset)
{
    constexpr quint64 UNIT = NLzxDecoder::FRAME_SIZE;
    constexpr quint64 MAX_INTERVAL = 64 * 1024 * 1024;
    constexpr quint64 MAX_TABLE_SIZE = 64 * 1024 * 1024;
    const auto findItem = [&items](QLatin1StringView ending) -> const NChmItem&
    {
        const auto found = std::ranges::find_if(items, [ending](const NChmItem& item)
                                                {
                                                    return item.section == 0 && item.path.startsWith(QLatin1StringView("::DataSpace/Storage/MSCompressed/")) && item.path.endsWith(ending);
                                                });
        if(found == items.end())
        {
            ThrowUnsupported(QStringLiteral("chm"));
        }
        return *found;
    };

    NByteParser control(file.ReadBlock(dataOffset + findItem(QLatin1StringView("/ControlData")).offset, 6 * sizeof(quint32)));
    control.Skip(sizeof(quint32));
    if(control.ReadBytes(4) != QByteArrayView("LZXC"))
    {
        ThrowUnsupported(QStringLiteral("chm"));
    }
    const quint64 unit = control.ReadLe32() >= 2 ? UNIT : 1;
    NChmContent content;
    content.interval = control.ReadLe32() * unit;
    const quint64 windowSize = control.ReadLe32() * unit;
    content.windowBits = static_cast<unsigned>(std::bit_width(windowSize) - 1);
    if(content.interval == 0 || content.interval % UNIT != 0 || content.interval > MAX_INTERVAL || !std::has_single_bit(windowSize))
    {
        ThrowDamaged();
    }

    const NChmItem& tableItem = findItem(QLatin1StringView("/ResetTable"));
    if(tableItem.size > MAX_TABLE_SIZE)
    {
        ThrowDamaged();
    }
    NByteParser table(file.ReadBlock(dataOffset + tableItem.offset, tableItem.size));
    table.Skip(sizeof(quint32)); // version
    const quint32 frameCount = table.ReadLe32();
    const quint32 entrySize = table.ReadLe32();
    const quint32 tableOffset = table.ReadLe32();
    content.size = table.ReadLe64();
    const quint64 packedSize = table.ReadLe64();
    if(entrySize != sizeof(quint64) || table.ReadLe64() != UNIT)
    {
        ThrowUnsupported(QStringLiteral("chm"));
    }
    const quint64 start = dataOffset + findItem(QLatin1StringView("/Content")).offset;
    const quint64 framesPerInterval = content.interval / UNIT;
    const quint64 intervalCount = (content.size + content.interval - 1) / content.interval;
    for(quint64 index = 0; index < intervalCount; index++)
    {
        const quint64 frame = index * framesPerInterval;
        if(frame >= frameCount)
        {
            ThrowDamaged();
        }
        table.Seek(tableOffset + frame * entrySize);
        content.offsets.push_back(start + table.ReadLe64());
    }
    content.offsets.push_back(start + packedSize);
    if(!std::ranges::is_sorted(content.offsets))
    {
        ThrowDamaged();
    }
    return content;
}

// Opens the unpacked data of the packed section.
NSourcePtr OpenContent(const NFileReaderPtr& file, const std::shared_ptr<const NChmContent>& content)
{
    const quint64 count = content->offsets.size() - 1;
    return std::make_unique<NBlockSource>(count, content->interval, [file, content](quint64 index)
                                          {
                                              const quint64 size = std::min(content->interval, content->size - index * content->interval);
                                              const quint64 offset = content->offsets[index];
                                              const NLzxStyle style{ content->windowBits, false };
                                              NLzxSource source(MakeInput(std::make_unique<NFileSource>(file, offset, content->offsets[index + 1] - offset)), style, size);
                                              NBlockSource::NBlock data(static_cast<size_t>(size));
                                              source.ReadExact(data.data(), data.size());
                                              return data;
                                          });
}

NArchiveEntry MakeEntry(const NChmItem& item)
{
    NArchiveEntry entry;
    entry.path = item.path.sliced(1);
    entry.isDirectory = entry.path.endsWith(QLatin1Char('/'));
    entry.size = static_cast<qint64>(item.size);
    return entry;
}

}

QStringList NChmFormat::GetSuffixes() const
{
    return { QStringLiteral("chm") };
}

bool NChmFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, 4) == QByteArrayView("ITSF") && file.GetSize() > HEADER_SIZE;
    return isMatch;
}

NArchiveReaderPtr NChmFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 DIRECTORY_FIELD = 0x48;
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Skip(4);
    const quint32 version = header.ReadLe32();
    header.Seek(DIRECTORY_FIELD);
    const quint64 directoryOffset = header.ReadLe64();
    const quint64 directorySize = header.ReadLe64();
    const quint64 dataOffset = version >= 3 ? header.ReadLe64() : directoryOffset + directorySize;

    std::vector<NChmItem> items = ReadDirectory(*file, directoryOffset);
    const bool hasPacked = std::ranges::any_of(items, [](const NChmItem& item)
                                               {
                                                   return item.section == PACKED_SECTION && item.size > 0;
                                               });
    std::shared_ptr<const NChmContent> content;
    if(hasPacked)
    {
        content = std::make_shared<const NChmContent>(ReadContent(*file, items, dataOffset));
    }

    // Names without a slash belong to the format itself.
    std::erase_if(items, [](const NChmItem& item)
                  {
                      return item.path.size() < 2 || !item.path.startsWith(QLatin1Char('/'));
                  });
    std::ranges::stable_sort(items, {}, &NChmItem::offset);
    auto reader = std::make_unique<NPackedReader>();
    for(const NChmItem& item : items)
    {
        NArchiveEntry entry = MakeEntry(item);
        if(entry.isDirectory || item.size == 0)
        {
            reader->AddEntry(std::move(entry));
        }
        else if(item.section == 0)
        {
            reader->AddFile(std::move(entry), item.size, std::nullopt, [file, offset = dataOffset + item.offset, size = item.size]
                            {
                                NSourcePtr source = std::make_unique<NFileSource>(file, offset, size);
                                return source;
                            });
        }
    }
    quint64 streamEnd = std::numeric_limits<quint64>::max(); // end of the last file in the stream, or no stream yet
    for(const NChmItem& item : items)
    {
        if(item.section != PACKED_SECTION || item.size == 0 || item.path.endsWith(QLatin1Char('/')))
        {
            continue;
        }
        if(item.offset < streamEnd)
        {
            // The first file, or one that uses the same data as the file before it
            reader->AddStream([file, content]
                              {
                                  NSourcePtr source = OpenContent(file, content);
                                  return source;
                              });
        }
        reader->AddFile(MakeEntry(item), NPackedFile{ item.offset, item.size, std::nullopt, {}, {} });
        streamEnd = item.offset + item.size;
    }
    return reader;
}

}
