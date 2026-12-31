#include "NElfFormat.h"

#include "NByteParser.h"
#include "NFileSource.h"
#include "NInflateDecoder.h"
#include "NMemorySource.h"
#include "NPackedReader.h"
#include "NProgramFile.h"
#include "NStreamPacker.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 IDENT_SIZE = 16;
constexpr quint64 MAX_SECTIONS = 1000000;

// Reads numbers in the byte order and the word size of the program.
class NElfParser final
{
public:
    NElfParser(const QByteArray& data, bool isLong, bool isBigEndian)
        : bytes(data)
        , isLong(isLong)
        , isBigEndian(isBigEndian)
    {
    }

    [[nodiscard]] quint16 ReadHalf()
    {
        const quint16 value = this->isBigEndian ? this->bytes.ReadBe16() : this->bytes.ReadLe16();
        return value;
    }

    [[nodiscard]] quint32 ReadWord()
    {
        const quint32 value = this->isBigEndian ? this->bytes.ReadBe32() : this->bytes.ReadLe32();
        return value;
    }

    // 4 bytes in 32 bit programs, 8 bytes in others
    [[nodiscard]] quint64 ReadAddress()
    {
        if(!this->isLong)
        {
            const quint32 value = ReadWord();
            return value;
        }
        const quint64 value = this->isBigEndian ? this->bytes.ReadBe64() : this->bytes.ReadLe64();
        return value;
    }

    void Skip(quint64 size)
    {
        this->bytes.Skip(size);
    }

    void SkipAddress(int count = 1)
    {
        this->bytes.Skip(static_cast<quint64>(count) * (this->isLong ? sizeof(quint64) : sizeof(quint32)));
    }

private:
    NByteParser bytes;
    bool isLong;
    bool isBigEndian;
};

class NElfReader final
{
public:
    explicit NElfReader(NFileReaderPtr file)
        : file(std::move(file))
    {
        const QByteArray ident = this->file->ReadBlock(0, IDENT_SIZE);
        this->isLong = ident.at(4) == 2;
        this->isBigEndian = ident.at(5) == 2;
    }

    NArchiveReaderPtr Open()
    {
        const quint64 headerSize = this->isLong ? 64 : 52;
        NElfParser header = Parse(IDENT_SIZE, headerSize - IDENT_SIZE);
        header.Skip(8); // kind, machine and version
        header.SkipAddress();
        const quint64 segmentPos = header.ReadAddress();
        const quint64 sectionPos = header.ReadAddress();
        header.Skip(6); // flags and header size
        const quint64 segmentSize = header.ReadHalf();
        const quint64 segmentCount = header.ReadHalf();
        const quint64 sectionSize = header.ReadHalf();
        const quint64 sectionCount = header.ReadHalf();
        const quint32 nameSection = header.ReadHalf();
        this->end = headerSize;
        ReadSegments(segmentPos, segmentSize, segmentCount);
        if(sectionPos != 0)
        {
            ReadSections(sectionPos, sectionSize, sectionCount, nameSection);
        }
        // Without sections, as in packed programs, the segments are all there is.
        const std::vector<NExtent> parts = this->reader->GetEntries().isEmpty() ? this->segments : std::vector<NExtent>();
        for(size_t index = 0; index < parts.size(); index++)
        {
            NProgramFile::AddPart(*this->reader, this->file, QStringLiteral("segments/%1.bin").arg(index), parts[index]);
        }
        NProgramFile::AddTail(*this->reader, this->file, this->end);
        return std::move(this->reader);
    }

private:
    [[nodiscard]] NElfParser Parse(quint64 offset, quint64 size) const
    {
        NElfParser parser(this->file->ReadBlock(offset, size), this->isLong, this->isBigEndian);
        return parser;
    }

    void ReadSegments(quint64 position, quint64 entrySize, quint64 count)
    {
        for(quint64 index = 0; index < count; index++)
        {
            NElfParser segment = Parse(position + index * entrySize, entrySize);
            segment.Skip(this->isLong ? 8 : 4); // kind, and flags in 64 bit programs
            const quint64 offset = segment.ReadAddress();
            segment.SkipAddress(2);
            const quint64 size = segment.ReadAddress();
            if(size > 0)
            {
                this->segments.push_back({ offset, size });
                this->end = std::max(this->end, offset + size);
            }
        }
        this->end = std::max(this->end, count > 0 ? position + count * entrySize : 0);
    }

    struct NSection
    {
        quint32 name;
        quint32 kind;
        quint64 flags;
        quint64 offset;
        quint64 size;
        quint32 link;
    };

    [[nodiscard]] NSection ReadSection(quint64 position, quint64 entrySize) const
    {
        NElfParser parser = Parse(position, entrySize);
        NSection section{};
        section.name = parser.ReadWord();
        section.kind = parser.ReadWord();
        section.flags = parser.ReadAddress();
        parser.SkipAddress();
        section.offset = parser.ReadAddress();
        section.size = parser.ReadAddress();
        section.link = parser.ReadWord();
        return section;
    }

    void ReadSections(quint64 position, quint64 entrySize, quint64 count, quint32 nameSection)
    {
        constexpr quint32 NOTHING = 0;
        constexpr quint32 NO_DATA = 8; // zeros that exist only in memory
        constexpr quint64 COMPRESSED = 0x800;
        constexpr quint32 LONG_INDEX = 0xFFFF;
        // The first section is empty. It has the numbers that are too large for the header.
        const NSection first = ReadSection(position, entrySize);
        count = count == 0 ? first.size : count;
        nameSection = nameSection == LONG_INDEX ? first.link : nameSection;
        if(count > MAX_SECTIONS)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        QByteArray names;
        if(nameSection > 0 && nameSection < count)
        {
            const NSection table = ReadSection(position + nameSection * entrySize, entrySize);
            names = this->file->ReadBlock(table.offset, table.size);
        }
        for(quint64 index = 1; index < count; index++)
        {
            const NSection section = ReadSection(position + index * entrySize, entrySize);
            if(section.kind == NOTHING || section.kind == NO_DATA)
            {
                continue;
            }
            QString name;
            if(section.name < static_cast<quint64>(names.size()))
            {
                const qsizetype nameEnd = names.indexOf('\0', section.name);
                name = QString::fromUtf8(names.sliced(section.name, (nameEnd < 0 ? names.size() : nameEnd) - section.name));
            }
            const QString path = QStringLiteral("sections/") + NProgramFile::CleanName(name.isEmpty() ? QStringLiteral("section-%1").arg(index) : name);
            const NExtent data{ section.offset, section.size };
            if(section.flags & COMPRESSED)
            {
                AddCompressed(path, data);
            }
            else
            {
                NProgramFile::AddPart(*this->reader, this->file, path, data);
            }
            this->end = std::max(this->end, section.offset + section.size);
        }
        this->end = std::max(this->end, position + count * entrySize);
    }

    // Debug data starts with a header if it is compressed: method, size and alignment.
    void AddCompressed(const QString& path, const NExtent& data)
    {
        constexpr quint32 ZLIB = 1;
        constexpr quint32 ZSTD = 2;
        constexpr quint64 ZLIB_HEADER_SIZE = 2;
        const quint64 headerSize = this->isLong ? 24 : 12;
        if(data.size < headerSize + ZLIB_HEADER_SIZE)
        {
            ThrowDamaged();
        }
        NElfParser header = Parse(data.offset, headerSize);
        const quint32 method = header.ReadWord();
        header.Skip(this->isLong ? sizeof(quint32) : 0);
        const quint64 size = header.ReadAddress();
        if(method != ZLIB && method != ZSTD)
        {
            NProgramFile::AddPart(*this->reader, this->file, path, data);
            return;
        }
        const quint64 skipped = headerSize + (method == ZLIB ? ZLIB_HEADER_SIZE : 0);
        const NExtent packed{ data.offset + skipped, data.size - skipped };
        NArchiveEntry entry;
        entry.path = path;
        entry.size = static_cast<qint64>(size);
        this->reader->AddFile(std::move(entry), size, std::nullopt, [file = this->file, packed, method]
                              {
                                  NSourcePtr source = std::make_unique<NFileSource>(file, packed.offset, packed.size);
                                  if(method == ZLIB)
                                  {
                                      source = std::make_unique<NInflateDecoder>(MakeInput(std::move(source)));
                                  }
                                  else
                                  {
                                      source = NStreamPacker::Open(NPackerKind::ZSTD, std::move(source));
                                  }
                                  return source;
                              });
    }

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    std::vector<NExtent> segments;
    quint64 end = 0; // of the program. More data can follow it.
    bool isLong = false;
    bool isBigEndian = false;
};

}

QStringList NElfFormat::GetSuffixes() const
{
    return { QStringLiteral("elf"), QStringLiteral("so"), QStringLiteral("ko"), QStringLiteral("o") };
}

bool NElfFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray ident = file.Peek(0, IDENT_SIZE);
    const bool isMatch = ident.size() == static_cast<qsizetype>(IDENT_SIZE) && ident.startsWith(QByteArrayLiteral("\x7F"
                                                                                                                  "ELF")) &&
                         (ident.at(4) == 1 || ident.at(4) == 2) && (ident.at(5) == 1 || ident.at(5) == 2);
    return isMatch;
}

NArchiveReaderPtr NElfFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NElfReader(file).Open();
    return reader;
}

}
