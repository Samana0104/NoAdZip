#include "NMachFormat.h"

#include <QtEndian>

#include "NByteParser.h"
#include "NNestedReader.h"
#include "NPackedReader.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC_32 = 0xFEEDFACE;
constexpr quint32 MAGIC_64 = 0xFEEDFACF;
constexpr quint32 UNIVERSAL = 0xCAFEBABE;
constexpr quint32 UNIVERSAL_64 = 0xCAFEBABF;
constexpr quint32 MAX_PROCESSORS = 30; // Java classes start with the same magic number and a version above this

struct NProgramPart
{
    QString processor;
    NExtent data;
};

[[nodiscard]] quint32 ReadMagic(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, sizeof(quint32));
    const quint32 magic = head.size() == sizeof(quint32) ? qFromBigEndian<quint32>(head.constData()) : 0;
    return magic;
}

[[nodiscard]] bool IsProgram(quint32 magic)
{
    return magic == MAGIC_32 || magic == MAGIC_64 || magic == qbswap(MAGIC_32) || magic == qbswap(MAGIC_64);
}

[[nodiscard]] QString GetProcessor(quint32 kind, quint32 variant)
{
    struct NKnown
    {
        quint32 kind;
        QLatin1StringView name;
    };
    static constexpr std::array KNOWN{
        NKnown{ 7, QLatin1StringView("i386") },
        NKnown{ 0x01000007, QLatin1StringView("x86_64") },
        NKnown{ 12, QLatin1StringView("arm") },
        NKnown{ 0x0100000C, QLatin1StringView("arm64") },
        NKnown{ 0x0200000C, QLatin1StringView("arm64_32") },
        NKnown{ 18, QLatin1StringView("ppc") },
        NKnown{ 0x01000012, QLatin1StringView("ppc64") },
    };
    // Some files have the same processor twice, such as arm64 and arm64e.
    constexpr quint32 VARIANT_MASK = 0x00FFFFFF;
    constexpr quint32 ARM64 = 0x0100000C;
    constexpr quint32 ARM64E = 2;
    const auto known = std::ranges::find(KNOWN, kind, &NKnown::kind);
    QString name = known != KNOWN.end() ? QString(known->name) : QStringLiteral("processor-%1").arg(kind);
    if(kind == ARM64 && (variant & VARIANT_MASK) == ARM64E)
    {
        name += QLatin1Char('e');
    }
    return name;
}

[[nodiscard]] std::vector<NProgramPart> ReadParts(const NFileReader& file, bool isLong)
{
    constexpr quint64 HEADER_SIZE = 8;
    const quint64 entrySize = isLong ? 32 : 20;
    const quint32 count = NByteParser(file.ReadBlock(sizeof(quint32), sizeof(quint32))).ReadBe32();
    NByteParser table(file.ReadBlock(HEADER_SIZE, count * entrySize));
    std::vector<NProgramPart> parts;
    for(quint32 index = 0; index < count; index++)
    {
        table.Seek(index * entrySize);
        const quint32 kind = table.ReadBe32();
        const quint32 variant = table.ReadBe32();
        const quint64 offset = isLong ? table.ReadBe64() : table.ReadBe32();
        const quint64 size = isLong ? table.ReadBe64() : table.ReadBe32();
        if(offset > file.GetSize() || size > file.GetSize() - offset)
        {
            ThrowDamaged();
        }
        parts.push_back({ GetProcessor(kind, variant), { offset, size } });
    }
    return parts;
}

// Reads the program for one processor.
class NMachReader final
{
public:
    explicit NMachReader(NFileReaderPtr file)
        : file(std::move(file))
    {
        const quint32 magic = ReadMagic(*this->file);
        this->isLong = magic == MAGIC_64 || magic == qbswap(MAGIC_64);
        this->isBigEndian = magic == MAGIC_32 || magic == MAGIC_64;
    }

    NArchiveReaderPtr Open()
    {
        constexpr quint32 SEGMENT_32 = 0x1;
        constexpr quint32 SEGMENT_64 = 0x19;
        constexpr quint64 COMMAND_SIZE = 8;
        const quint64 headerSize = this->isLong ? 32 : 28;
        NByteParser header(this->file->ReadBlock(0, headerSize));
        header.Seek(16);
        const quint32 count = ReadWord(header);
        const quint32 size = ReadWord(header);
        const QByteArray commands = this->file->ReadBlock(headerSize, size);
        quint64 position = 0;
        for(quint32 index = 0; index < count; index++)
        {
            NByteParser command(commands);
            command.Seek(position);
            const quint32 kind = ReadWord(command);
            const quint32 length = ReadWord(command);
            if(length < COMMAND_SIZE || length > static_cast<quint64>(commands.size()) - position)
            {
                ThrowDamaged();
            }
            if(kind == SEGMENT_32 || kind == SEGMENT_64)
            {
                ReadSegment(commands.sliced(static_cast<qsizetype>(position), length), kind == SEGMENT_64);
            }
            position += length;
        }
        return std::move(this->reader);
    }

private:
    [[nodiscard]] quint32 ReadWord(NByteParser& bytes) const
    {
        const quint32 value = this->isBigEndian ? bytes.ReadBe32() : bytes.ReadLe32();
        return value;
    }

    [[nodiscard]] quint64 ReadAddress(NByteParser& bytes, bool isLongAddress) const
    {
        if(!isLongAddress)
        {
            const quint32 value = ReadWord(bytes);
            return value;
        }
        const quint64 value = this->isBigEndian ? bytes.ReadBe64() : bytes.ReadLe64();
        return value;
    }

    [[nodiscard]] static QString ReadName(NByteParser& bytes)
    {
        constexpr quint64 NAME_SIZE = 16;
        const QByteArray name = bytes.ReadBytes(NAME_SIZE);
        const QString text = NProgramFile::CleanName(QString::fromUtf8(name.split('\0').constFirst()));
        return text;
    }

    void ReadSegment(const QByteArray& command, bool isLongSegment)
    {
        // Kinds of sections that are zero and exist only in memory
        constexpr std::array<quint32, 3> ZERO_KINDS{ 0x1, 0xC, 0x12 };
        constexpr quint32 KIND_MASK = 0xFF;
        const int addressSize = isLongSegment ? 8 : 4;
        NByteParser bytes(command);
        bytes.Skip(8);
        const QString segment = ReadName(bytes);
        bytes.Skip(static_cast<quint64>(addressSize) * 2);
        const quint64 offset = ReadAddress(bytes, isLongSegment);
        const quint64 size = ReadAddress(bytes, isLongSegment);
        bytes.Skip(8);
        const quint32 count = ReadWord(bytes);
        bytes.Skip(4);
        for(quint32 index = 0; index < count; index++)
        {
            const QString section = ReadName(bytes);
            const QString folder = ReadName(bytes); // object files have one segment for all
            bytes.Skip(static_cast<quint64>(addressSize));
            const quint64 sectionSize = ReadAddress(bytes, isLongSegment);
            const quint64 sectionOffset = ReadWord(bytes);
            bytes.Skip(12);
            const quint32 kind = ReadWord(bytes) & KIND_MASK;
            bytes.Skip(isLongSegment ? 12 : 8);
            if(std::ranges::find(ZERO_KINDS, kind) == ZERO_KINDS.end() && sectionSize > 0)
            {
                NProgramFile::AddPart(*this->reader, this->file, folder + QLatin1Char('/') + section, { sectionOffset, sectionSize });
            }
        }
        // Symbols and the signature
        if(count == 0 && size > 0)
        {
            NProgramFile::AddPart(*this->reader, this->file, segment, { offset, size });
        }
    }

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    bool isLong = false;
    bool isBigEndian = false;
};

}

QStringList NMachFormat::GetSuffixes() const
{
    return { QStringLiteral("dylib"), QStringLiteral("bundle"), QStringLiteral("macho") };
}

bool NMachFormat::IsMatch(const NFileReader& file) const
{
    const quint32 magic = ReadMagic(file);
    bool isMatch = IsProgram(magic);
    if(magic == UNIVERSAL || magic == UNIVERSAL_64)
    {
        const QByteArray count = file.Peek(sizeof(quint32), sizeof(quint32));
        const quint32 processors = count.size() == sizeof(quint32) ? qFromBigEndian<quint32>(count.constData()) : 0;
        isMatch = processors > 0 && processors <= MAX_PROCESSORS;
    }
    return isMatch;
}

NArchiveReaderPtr NMachFormat::Open(const NFileReaderPtr& file) const
{
    const quint32 magic = ReadMagic(*file);
    if(IsProgram(magic))
    {
        NArchiveReaderPtr reader = NMachReader(file).Open();
        return reader;
    }
    auto result = std::make_unique<NNestedReader>();
    const std::vector<NProgramPart> parts = ReadParts(*file, magic == UNIVERSAL_64);
    for(const NProgramPart& part : parts)
    {
        const auto view = std::make_shared<NFileReader>(file, std::vector<NExtent>{ part.data });
        NArchiveReaderPtr reader;
        if(IsProgram(ReadMagic(*view)))
        {
            reader = NMachReader(view).Open();
        }
        else
        {
            // Libraries for linking are archives.
            auto whole = std::make_unique<NPackedReader>();
            NProgramFile::AddPart(*whole, view, QStringLiteral("library.a"), { 0, view->GetSize() });
            reader = std::move(whole);
        }
        result->Add(std::move(reader), [&part](const QString& path)
                    {
                        const QString newPath = part.processor + QLatin1Char('/') + path;
                        return newPath;
                    });
    }
    return result;
}

}
