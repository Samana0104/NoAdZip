#include "NCramfsFormat.h"

#include <QSet>
#include <QtEndian>

#include "NBlockSource.h"
#include "NByteParser.h"
#include "NFileSource.h"
#include "NInflateDecoder.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PAGE = 4096;
constexpr quint64 INODE_SIZE = 12;
constexpr quint64 ROOT_OFFSET = 64;
constexpr quint64 BOOT_PADDING = 512;
constexpr quint32 HAS_HOLES = 0x100;

bool HasMagic(const NFileReader& file, quint64 offset)
{
    const QByteArray head = file.Peek(offset, 32);
    const bool match = head.size() == 32 && head.startsWith("\x45\x3d\xcd\x28") && head.endsWith("Compressed ROMFS");
    return match;
}

NBlockSource::NBlock InflatePage(const NFileReaderPtr& file, quint64 pos, quint64 end, size_t size, bool hasHoles)
{
    NBlockSource::NBlock block(size);
    if(pos == end && hasHoles)
    {
        return block;
    }
    if(end < pos || end - pos < 6 || end - pos > 2 * PAGE || end > file->GetSize())
    {
        ThrowDamaged();
    }
    const quint16 header = NByteParser(file->ReadBlock(pos, 2)).ReadBe16();
    if((header & 0x0F00) != 0x0800 || header >= 0x8000 || (header & 0x20) || header % 31)
    {
        ThrowDamaged();
    }
    NInflateDecoder decoder(MakeInput(std::make_unique<NFileSource>(file, pos + 2, end - pos - 6)));
    decoder.ReadExact(block.data(), size);
    quint8 extra = 0;
    if(decoder.Read(&extra, 1))
    {
        ThrowDamaged();
    }
    quint32 a = 1;
    quint32 b = 0;
    for(const quint8 value : block)
    {
        a = (a + value) % 65521;
        b = (b + a) % 65521;
    }
    if(((b << 16) | a) != NByteParser(file->ReadBlock(end - 4, 4)).ReadBe32())
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    return block;
}

void AddFile(NPackedReader& reader, const NFileReaderPtr& file, NArchiveEntry entry, quint64 start, bool holes)
{
    const quint64 size = entry.size;
    if(!size)
    {
        reader.AddEntry(std::move(entry));
        return;
    }
    const quint64 pages = (size + PAGE - 1) / PAGE;
    reader.AddFile(std::move(entry), size, std::nullopt, [file, start, pages, size, holes]
                   {
                       const QByteArray table = file->ReadBlock(start, pages * 4);
                       auto source = std::make_unique<NBlockSource>(pages, PAGE, [file, start, table, size, holes](quint64 index)
                       {
                           const char* pointer = table.constData() + index * 4;
                           const quint64 pos = index ? qFromLittleEndian<quint32>(pointer - 4) : start + table.size();
                           const quint64 end = qFromLittleEndian<quint32>(pointer);
                           const size_t count = static_cast<size_t>(std::min(PAGE, size - index * PAGE));
                           NBlockSource::NBlock block = InflatePage(file, pos, end, count, holes);
                           return block;
                       });
                       return source;
                   });
}

struct NDirectory
{
    QString prefix;
    quint64 pos;
    quint64 size;
    int depth;
};

}

QStringList NCramfsFormat::GetSuffixes() const
{
    return { QStringLiteral("cramfs"), QStringLiteral("cram"), QStringLiteral("img") };
}

bool NCramfsFormat::IsMatch(const NFileReader& file) const
{
    const bool match = HasMagic(file, 0) || HasMagic(file, BOOT_PADDING);
    return match;
}

NArchiveReaderPtr NCramfsFormat::Open(const NFileReaderPtr& file) const
{
    const quint64 start = HasMagic(*file, 0) ? 0 : BOOT_PADDING;
    NByteParser header(file->ReadBlock(start, ROOT_OFFSET + INODE_SIZE));
    header.Skip(8);
    const quint32 flags = header.ReadLe32();
    if(flags & ~0x7FFU)
    {
        ThrowUnsupported(QStringLiteral("CramFS extended pointers"));
    }
    header.Seek(ROOT_OFFSET);
    if(!NUnixMode(header.ReadLe32()).IsDirectory())
    {
        ThrowDamaged();
    }
    const quint64 size = header.ReadLe32() & 0xFFFFFF;
    const quint64 offset = (header.ReadLe32() >> 6) * 4;
    auto reader = std::make_unique<NPackedReader>();
    std::vector<NDirectory> pending{ { {}, offset, size, 0 } };
    QSet<quint64> seen;
    while(!pending.empty())
    {
        const NDirectory dir = std::move(pending.back());
        pending.pop_back();
        if(!dir.size)
        {
            continue;
        }
        if(dir.depth > 128 || dir.prefix.size() > 4096 || seen.contains(dir.pos))
        {
            ThrowDamaged();
        }
        seen.insert(dir.pos);
        NByteParser items(file->ReadBlock(dir.pos, dir.size));
        while(items.GetLeft())
        {
            const NUnixMode mode(items.ReadLe32());
            const quint64 length = items.ReadLe32() & 0xFFFFFF;
            const quint32 field = items.ReadLe32();
            const quint64 pos = (field >> 6) * 4;
            QByteArray name = items.ReadBytes((field & 63) * 4);
            while(name.endsWith('\0'))
            {
                name.chop(1);
            }
            if(name.isEmpty() || name.contains('\0') || name.contains('/') || name.contains('\\') || name == "." || name == ".." ||
               (length && (pos < start + ROOT_OFFSET + INODE_SIZE || pos >= file->GetSize())))
            {
                ThrowDamaged();
            }
            if(reader->GetEntries().size() >= 500000)
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
            }
            NArchiveEntry entry;
            entry.path = dir.prefix + NNameDecoder::Decode(name);
            entry.isDirectory = mode.IsDirectory();
            if(entry.isDirectory)
            {
                pending.push_back({ entry.path + QLatin1Char('/'), pos, length, dir.depth + 1 });
                reader->AddEntry(std::move(entry));
            }
            else if(mode.IsFile() || mode.IsSymLink())
            {
                entry.isLinkData = mode.IsSymLink();
                entry.isExecutable = mode.IsExecutable();
                entry.size = length;
                AddFile(*reader, file, std::move(entry), pos, flags & HAS_HOLES);
            }
        }
    }
    return reader;
}

}
