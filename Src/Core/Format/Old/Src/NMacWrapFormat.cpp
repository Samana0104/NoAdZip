#include "NMacWrapFormat.h"

#include <QFileInfo>
#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NCompactProFormat.h"
#include "NFileSource.h"
#include "NFuzzMode.h"
#include "NMacFile.h"
#include "NMemorySource.h"
#include "NRunDecoder.h"
#include "NStuffItFormat.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 BINARY_HEADER_SIZE = 128;
constexpr quint8 NO_VALUE = 0xFF;
constexpr size_t MAX_TEXT_SEARCH = 64 * 1024; // mail headers can come first

// The parts of the file, and what they are in
struct NWrapped
{
    NMacFile mac;
    NFileReaderPtr container;
    NExtent data;
    NExtent resource;
};

// MacBinary: a header of 128 bytes, the data, and the resources. Its mark is that some bytes are zero.
std::optional<NWrapped> ReadBinary(const NFileReader& file)
{
    constexpr quint8 MAX_NAME = 63;
    constexpr quint64 DATA_SIZE_POS = 83;
    constexpr quint64 FLAGS_POS = 73;
    constexpr quint64 KIND_POS = 65;
    constexpr quint64 VERSION_POS = 122;
    constexpr quint64 CRC_POS = 124;
    constexpr quint8 SECOND_VERSION = 129;
    const QByteArray bytes = file.Peek(0, BINARY_HEADER_SIZE);
    if(bytes.size() != static_cast<qsizetype>(BINARY_HEADER_SIZE) || bytes[0] != 0 || bytes[74] != 0 || bytes[82] != 0 || bytes[1] < 0 || bytes[1] > MAX_NAME)
    {
        return std::nullopt;
    }
    NWrapped wrapped;
    wrapped.mac.name = bytes.sliced(2, bytes[1]);
    NByteParser parser(bytes);
    parser.Seek(KIND_POS);
    wrapped.mac.kind = parser.ReadBytes(static_cast<quint64>(wrapped.mac.kind.size()));
    parser.Seek(FLAGS_POS);
    wrapped.mac.flags = static_cast<quint16>(parser.ReadU8() << 8);
    parser.Seek(DATA_SIZE_POS);
    wrapped.data = { BINARY_HEADER_SIZE, parser.ReadBe32() };
    wrapped.resource.size = parser.ReadBe32();
    wrapped.mac.created = parser.ReadBe32();
    wrapped.mac.modified = parser.ReadBe32();
    const quint64 plainSize = BINARY_HEADER_SIZE + wrapped.data.size + wrapped.resource.size;
    const bool isPadded = file.GetSize() != plainSize; // Some programs leave the padding out.
    wrapped.resource.offset = !isPadded ? wrapped.data.offset + wrapped.data.size : wrapped.data.offset + (wrapped.data.size + BINARY_HEADER_SIZE - 1) / BINARY_HEADER_SIZE * BINARY_HEADER_SIZE;
    const quint16 crc = qFromBigEndian<quint16>(bytes.constData() + CRC_POS);
    const bool hasCrc = crc != 0 && crc == NMacFile::GetCrc(0, { reinterpret_cast<const quint8*>(bytes.constData()), CRC_POS });
    const bool isFirstVersion = static_cast<quint8>(bytes[VERSION_POS]) < SECOND_VERSION && bytes.sliced(99, 27).count('\0') == 27;
    // The unused bytes of other files hold anything, but then the size has to fit.
    const auto pad = [](const quint64 size)
    {
        const quint64 padded = (size + BINARY_HEADER_SIZE - 1) / BINARY_HEADER_SIZE * BINARY_HEADER_SIZE;
        return padded;
    };
    const bool isExact = !isPadded || file.GetSize() == BINARY_HEADER_SIZE + pad(wrapped.data.size) + pad(wrapped.resource.size);
    const bool hasKind = std::ranges::none_of(wrapped.mac.kind, [](const char letter)
                                              {
                                                  return static_cast<quint8>(letter) < 0x20;
                                              });
    const bool isText = (hasCrc || !wrapped.mac.name.isEmpty()) && std::ranges::none_of(wrapped.mac.name, [](const char letter)
                                                                                        {
                                                                                            return static_cast<quint8>(letter) < 0x20;
                                                                                        });
    const quint64 end = wrapped.resource.size > 0 ? wrapped.resource.offset + wrapped.resource.size : wrapped.data.offset + wrapped.data.size;
    const bool isValid = isText && wrapped.data.size + wrapped.resource.size > 0 && end <= file.GetSize() && (hasCrc || isFirstVersion || (isExact && hasKind) || IS_FUZZING);
    return isValid ? std::optional(wrapped) : std::nullopt;
}

// BinHex: the same as letters, with run lengths
std::optional<NWrapped> ReadText(const NFileReaderPtr& file)
{
    constexpr quint64 MAX_SIZE = 1024ULL * 1024 * 1024;
    static constexpr std::array<quint8, 256> VALUES = []
    {
        std::array<quint8, 256> values{};
        values.fill(NO_VALUE);
        for(quint8 index = 0; index < NMacFile::TEXT_LETTERS.size(); index++)
        {
            values[static_cast<quint8>(NMacFile::TEXT_LETTERS[index])] = index;
        }
        return values;
    }();
    const qsizetype mark = file->Peek(0, MAX_TEXT_SEARCH).indexOf(NMacFile::TEXT_MARK);
    if(mark < 0)
    {
        return std::nullopt;
    }
    if(file->GetSize() > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const QByteArray text = file->ReadBlock(static_cast<quint64>(mark), file->GetSize() - static_cast<quint64>(mark));
    QByteArray packed;
    quint32 bits = 0;
    unsigned bitCount = 0;
    for(qsizetype pos = text.indexOf("\n:") < 0 ? text.indexOf("\r:") + 2 : text.indexOf("\n:") + 2; pos < text.size() && text[pos] != ':'; pos++)
    {
        const quint8 value = VALUES[static_cast<quint8>(text[pos])];
        if(value == NO_VALUE)
        {
            if(text[pos] == '\r' || text[pos] == '\n' || text[pos] == ' ' || text[pos] == '\t')
            {
                continue;
            }
            ThrowDamaged();
        }
        bits = bits << 6 | value;
        bitCount += 6;
        if(bitCount >= 8)
        {
            bitCount -= 8;
            packed += static_cast<char>(bits >> bitCount);
        }
    }
    QByteArray plain;
    NRunDecoder decoder(MakeInput(std::make_unique<NMemorySource>(packed)));
    constexpr size_t STEP = 256 * 1024;
    for(size_t count = STEP; count > 0;)
    {
        const qsizetype size = plain.size();
        if(static_cast<quint64>(size) > MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        plain.resize(size + static_cast<qsizetype>(STEP));
        count = decoder.Read(reinterpret_cast<quint8*>(plain.data() + size), STEP);
        plain.truncate(size + static_cast<qsizetype>(count));
    }

    NWrapped wrapped;
    NByteParser parser(plain);
    wrapped.mac.name = parser.ReadBytes(parser.ReadU8());
    parser.Skip(1);
    wrapped.mac.kind = parser.ReadBytes(static_cast<quint64>(wrapped.mac.kind.size()));
    wrapped.mac.flags = parser.ReadBe16();
    wrapped.data.size = parser.ReadBe32();
    wrapped.resource.size = parser.ReadBe32();
    // Each part is followed by its checksum.
    const auto check = [&parser, &plain](const quint64 start)
    {
        const quint16 crc = NMacFile::GetCrc(0, { reinterpret_cast<const quint8*>(plain.constData()) + start, static_cast<size_t>(parser.GetPos() - start) });
        if(parser.ReadBe16() != crc && !IS_FUZZING)
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
    };
    check(0);
    wrapped.data.offset = parser.GetPos();
    parser.Skip(wrapped.data.size);
    check(wrapped.data.offset);
    wrapped.resource.offset = parser.GetPos();
    parser.Skip(wrapped.resource.size);
    check(wrapped.resource.offset);
    const auto read = [plain](const quint64 offset, quint8* const out, const size_t size)
    {
        const QByteArrayView part = QByteArrayView(plain).sliced(static_cast<qsizetype>(std::min(offset, static_cast<quint64>(plain.size()))));
        const size_t count = std::min(size, static_cast<size_t>(part.size()));
        std::memcpy(out, part.data(), count);
        return count;
    };
    wrapped.container = std::make_shared<NFileReader>(file, static_cast<quint64>(plain.size()), read);
    return wrapped;
}

}

QStringList NMacWrapFormat::GetSuffixes() const
{
    return { QStringLiteral("hqx"), QStringLiteral("macbin"), QStringLiteral("bin") };
}

bool NMacWrapFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = ReadBinary(file) || file.Peek(0, MAX_TEXT_SEARCH).contains(NMacFile::TEXT_MARK);
    return isMatch;
}

NArchiveReaderPtr NMacWrapFormat::Open(const NFileReaderPtr& file) const
{
    std::optional<NWrapped> wrapped = ReadBinary(*file);
    if(wrapped)
    {
        wrapped->container = file;
    }
    else
    {
        wrapped = ReadText(file);
    }
    if(!wrapped)
    {
        ThrowDamaged();
    }
    const auto data = std::make_shared<NFileReader>(wrapped->container, std::vector<NExtent>{ wrapped->data });
    const NStuffItFormat stuffIt;
    const NCompactProFormat compactPro;
    NArchiveReaderPtr reader;
    if(stuffIt.IsMatch(*data))
    {
        reader = stuffIt.Open(data);
    }
    else if(compactPro.IsMatch(*data))
    {
        reader = compactPro.Open(data);
    }
    else
    {
        const auto open = [&wrapped](const NExtent& part)
        {
            return [container = wrapped->container, part]
            {
                NSourcePtr source = std::make_unique<NFileSource>(container, part.offset, part.size);
                return source;
            };
        };
        auto single = std::make_unique<NPackedReader>();
        const QString name = wrapped->mac.name.isEmpty() ? QFileInfo(file->GetPath()).completeBaseName() : NMacFile::DecodeName(wrapped->mac.name);
        wrapped->mac.AddTo(*single, name, wrapped->data.size, open(wrapped->data), static_cast<quint32>(wrapped->resource.size), open(wrapped->resource));
        reader = std::move(single);
    }
    return reader;
}

}
