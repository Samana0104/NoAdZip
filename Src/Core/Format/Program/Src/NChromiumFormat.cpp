#include "NChromiumFormat.h"

#include <QtEndian>

#include "NBrotliDecoder.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NGzipDecoder.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 ITEM_SIZE = 6;  // number, offset
constexpr quint64 ALIAS_SIZE = 4; // number, place in the list
constexpr QByteArrayView BROTLI_MAGIC{ "\x1E\x9B" };
constexpr quint64 BROTLI_HEADER_SIZE = 8; // the magic number and the plain size (48 bits)
constexpr QByteArrayView GZIP_MAGIC{ "\x1F\x8B\x08" };

struct NHeader
{
    quint64 size = 0;
    quint32 itemCount = 0;
    quint32 aliasCount = 0;
    bool isText = false; // everything without another type is a text
};

[[nodiscard]] std::optional<NHeader> ReadHeader(const NFileReader& file)
{
    constexpr size_t HEADER_SIZE = 12;
    constexpr quint32 OLD_VERSION = 4;
    constexpr quint32 VERSION = 5;
    constexpr quint8 UTF8 = 1;
    constexpr quint8 UTF16 = 2;
    const QByteArray data = file.Peek(0, HEADER_SIZE);
    if(data.size() < static_cast<qsizetype>(HEADER_SIZE))
    {
        return std::nullopt;
    }
    NByteParser bytes(data);
    const quint32 version = bytes.ReadLe32();
    NHeader header;
    quint8 encoding = 0;
    if(version == VERSION)
    {
        encoding = bytes.ReadU8();
        bytes.Skip(3);
        header.itemCount = bytes.ReadLe16();
        header.aliasCount = bytes.ReadLe16();
    }
    else if(version == OLD_VERSION)
    {
        header.itemCount = bytes.ReadLe32();
        encoding = bytes.ReadU8();
    }
    else
    {
        return std::nullopt;
    }
    header.size = bytes.GetPos();
    header.isText = encoding == UTF8 || encoding == UTF16;
    const quint64 dataStart = header.size + (quint64{ header.itemCount } + 1) * ITEM_SIZE + header.aliasCount * ALIAS_SIZE;
    if(encoding > UTF16 || header.itemCount > std::numeric_limits<quint16>::max() || dataStart > file.GetSize())
    {
        return std::nullopt;
    }
    // The first file starts where the list ends, and the last item only holds the end of the file.
    NByteParser first(file.Peek(header.size, ITEM_SIZE));
    first.Skip(sizeof(quint16));
    NByteParser last(file.Peek(header.size + header.itemCount * ITEM_SIZE, ITEM_SIZE));
    const bool isEnd = last.ReadLe16() == 0;
    return first.ReadLe32() == dataStart && isEnd && last.ReadLe32() <= file.GetSize() ? std::optional(header) : std::nullopt;
}

class NChromiumParser final
{
public:
    NChromiumParser(NFileReaderPtr file, const NHeader& header)
        : file(std::move(file))
        , header(header)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        NByteParser list(this->file->ReadBlock(this->header.size, (quint64{ this->header.itemCount } + 1) * ITEM_SIZE + this->header.aliasCount * ALIAS_SIZE));
        std::vector<quint64> starts;
        std::vector<quint16> numbers;
        for(quint32 index = 0; index <= this->header.itemCount; index++)
        {
            numbers.push_back(list.ReadLe16());
            starts.push_back(list.ReadLe32());
        }
        std::vector<NExtent> places;
        for(quint32 index = 0; index < this->header.itemCount; index++)
        {
            if(starts[index] > starts[index + 1])
            {
                ThrowDamaged();
            }
            places.push_back({ starts[index], starts[index + 1] - starts[index] });
            AddItem(numbers[index], places.back());
        }
        for(quint32 index = 0; index < this->header.aliasCount; index++)
        {
            const quint16 number = list.ReadLe16();
            const quint16 target = list.ReadLe16();
            if(target >= places.size())
            {
                ThrowDamaged();
            }
            AddItem(number, places[target]);
        }
        return std::move(this->reader);
    }

private:
    void AddItem(quint16 number, NExtent data)
    {
        constexpr size_t HEAD_SIZE = 64;
        const QByteArray head = this->file->Peek(data.offset, static_cast<size_t>(std::min<quint64>(data.size, HEAD_SIZE)));
        const auto getPath = [this, number](const QByteArray& plain)
        {
            QString suffix = NProgramFile::GuessSuffix(plain);
            if(suffix == QLatin1StringView("bin") && (this->header.isText || IsText(plain)))
            {
                suffix = plain.startsWith('<') ? QStringLiteral("html") : QStringLiteral("txt");
            }
            return QStringLiteral("%1.%2").arg(number).arg(suffix);
        };
        // The program unpacks these by itself when it needs them, and it also takes them without packing.
        const bool isBrotli = head.startsWith(BROTLI_MAGIC) && data.size >= BROTLI_HEADER_SIZE;
        if(!isBrotli && !head.startsWith(GZIP_MAGIC))
        {
            NGamePack::AddStored(*this->reader, this->file, getPath(head), data);
            return;
        }
        std::optional<quint64> size;
        if(isBrotli)
        {
            constexpr quint64 SIZE_MASK = (quint64{ 1 } << 48) - 1;
            size = qFromLittleEndian<quint64>(head.constData()) >> 16 & SIZE_MASK;
            data = { data.offset + BROTLI_HEADER_SIZE, data.size - BROTLI_HEADER_SIZE };
        }
        const auto open = [file = this->file, data, isBrotli]
        {
            NInputPtr input = MakeInput(std::make_unique<NFileSource>(file, data.offset, data.size));
            NSourcePtr source;
            if(isBrotli)
            {
                source = std::make_unique<NBrotliDecoder>(std::move(input));
            }
            else
            {
                source = std::make_unique<NGzipDecoder>(std::move(input));
            }
            return source;
        };
        QByteArray start(HEAD_SIZE, '\0');
        try
        {
            start.resize(static_cast<qsizetype>(open()->ReadFully(reinterpret_cast<quint8*>(start.data()), HEAD_SIZE)));
        }
        catch(const NArchiveError& error)
        {
            if(error.GetKind() != NArchiveErrorKind::DAMAGED)
            {
                throw;
            }
        }
        NArchiveEntry entry;
        entry.path = getPath(start);
        entry.size = size ? static_cast<qint64>(*size) : NArchiveEntry::UNKNOWN_SIZE;
        this->reader->AddFile(std::move(entry), size, std::nullopt, open);
    }

    [[nodiscard]] static bool IsText(const QByteArray& head)
    {
        return !head.isEmpty() && std::ranges::all_of(head, [](char letter)
                                                      {
                                                          const quint8 value = static_cast<quint8>(letter);
                                                          return value >= 0x20 || value == '\n' || value == '\r' || value == '\t';
                                                      });
    }

    NFileReaderPtr file;
    NHeader header;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

}

QStringList NChromiumFormat::GetSuffixes() const
{
    return { QStringLiteral("pak") };
}

bool NChromiumFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = ReadHeader(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NChromiumFormat::Open(const NFileReaderPtr& file) const
{
    const std::optional<NHeader> header = ReadHeader(*file);
    if(!header)
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = NChromiumParser(file, *header).Parse();
    return reader;
}

}
