#include "NSqueezeFormat.h"

#include <QFileInfo>

#include "NByteParser.h"
#include "NFileSource.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NRunDecoder.h"
#include "NSqueezeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_HEADER_SIZE = 512;

struct NSqueezeHeader
{
    QByteArray name;
    quint16 sum = 0;
    quint64 size = 0;
};

// Checks the sum of all bytes at the end of the data.
class NByteSumSource final : public NByteSource
{
public:
    NByteSumSource(NSourcePtr source, quint16 expected)
        : source(std::move(source))
        , expected(expected)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = this->source->Read(out, size);
        if(count == 0 && this->sum != this->expected)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
        this->sum = std::accumulate(out, out + count, this->sum, [](quint16 total, quint8 value)
                                    {
                                        return static_cast<quint16>(total + value);
                                    });
        return count;
    }

private:
    NSourcePtr source;
    quint16 expected;
    quint16 sum = 0;
};

std::optional<NSqueezeHeader> ReadHeader(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, MAX_HEADER_SIZE);
    const bool isFirst = head.startsWith("\x76\xFF");
    const bool isSecond = head.startsWith("\xFA\xFF");
    if(!isFirst && !isSecond)
    {
        return std::nullopt;
    }
    std::optional<NSqueezeHeader> result;
    try
    {
        NSqueezeHeader header;
        NByteParser parser(head);
        parser.Skip(sizeof(quint16));
        if(isFirst)
        {
            header.sum = parser.ReadLe16();
            header.name = parser.ReadCString();
        }
        else
        {
            header.name = parser.ReadCString();
            static_cast<void>(parser.ReadCString()); // date
            parser.Skip(sizeof(quint16));
            header.sum = parser.ReadLe16();
            parser.Skip(sizeof(quint32));
        }
        header.size = parser.GetPos();
        const bool isName = !header.name.isEmpty() && std::ranges::none_of(header.name, [](char letter)
                                                                           {
                                                                               return static_cast<quint8>(letter) < ' ';
                                                                           });
        result = isName ? std::optional(header) : std::nullopt;
    }
    catch(const NArchiveError&)
    {
        result.reset(); // some other file
    }
    return result;
}

}

QStringList NSqueezeFormat::GetSuffixes() const
{
    return { QStringLiteral("sq"), QStringLiteral("sq2"), QStringLiteral("qqq") };
}

bool NSqueezeFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = ReadHeader(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NSqueezeFormat::Open(const NFileReaderPtr& file) const
{
    const std::optional<NSqueezeHeader> header = ReadHeader(*file);
    if(!header)
    {
        ThrowDamaged();
    }
    NArchiveEntry entry;
    entry.path = NNameDecoder::Decode(header->name, 0, NNameDecoder::MS_DOS);
    entry.size = NArchiveEntry::UNKNOWN_SIZE;
    entry.modified = QFileInfo(file->GetPath()).lastModified();
    auto reader = std::make_unique<NPackedReader>();
    reader->AddFile(std::move(entry), std::nullopt, std::nullopt, [file, header = *header]
                    {
                        NSourcePtr source = std::make_unique<NFileSource>(file, header.size, file->GetSize() - header.size);
                        source = std::make_unique<NSqueezeDecoder>(MakeInput(std::move(source)));
                        source = std::make_unique<NRunDecoder>(MakeInput(std::move(source)));
                        source = std::make_unique<NByteSumSource>(std::move(source), header.sum);
                        return source;
                    });
    return reader;
}

}
