#include "NArcFormat.h"

#include "NByteParser.h"
#include "NChecksumSource.h"
#include "NCrushDecoder.h"
#include "NDistillDecoder.h"
#include "NFileSource.h"
#include "NLzwDecoder.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NRunDecoder.h"
#include "NSqueezeDecoder.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 ENTRY_MARK = 0x1A;
constexpr quint64 PREFIX_SIZE = 2; // mark and method
constexpr quint64 NAME_SIZE = 13;
constexpr quint64 FIXED_SIZE = NAME_SIZE + 10; // without the unpacked size
constexpr quint8 LAST_FILE_METHOD = 19;        // higher numbers are not files
constexpr quint8 CRUNCH_BITS = 12;

enum class NArcMethod : quint8
{
    END = 0,
    OLD_STORE = 1, // the header has no unpacked size
    STORE = 2,
    RUNS = 3,
    SQUEEZE = 4,
    CRUNCH = 8,
    SQUASH = 9,
    CRUSH = 10,
    DISTILL = 11
};

struct NArcItem
{
    quint8 method = 0;
    QByteArray name;
    quint32 packedSize = 0;
    quint32 size = 0;
    quint32 time = 0;
    quint16 crc = 0;
    quint64 dataOffset = 0;
};

// Returns nullopt at the end of the archive.
std::optional<NArcItem> ReadItem(const NFileReader& file, quint64 offset)
{
    NByteParser prefix(file.ReadBlock(offset, PREFIX_SIZE));
    if(prefix.ReadU8() != ENTRY_MARK)
    {
        ThrowDamaged();
    }
    NArcItem item;
    item.method = prefix.ReadU8();
    if(item.method == static_cast<quint8>(NArcMethod::END))
    {
        return std::nullopt;
    }
    const bool isOld = item.method == static_cast<quint8>(NArcMethod::OLD_STORE);
    const quint64 size = FIXED_SIZE + (isOld ? 0 : sizeof(quint32));
    NByteParser parser(file.ReadBlock(offset + PREFIX_SIZE, size));
    item.name = parser.ReadBytes(NAME_SIZE);
    const qsizetype nameEnd = item.name.indexOf('\0');
    item.name.truncate(std::max<qsizetype>(nameEnd, 0));
    const bool isName = !item.name.isEmpty() && std::ranges::none_of(item.name, [](char letter)
                                                                     {
                                                                         return static_cast<quint8>(letter) <= ' ';
                                                                     });
    item.packedSize = parser.ReadLe32();
    const quint32 date = parser.ReadLe16();
    item.time = (date << 16) | parser.ReadLe16();
    item.crc = parser.ReadLe16();
    item.size = isOld ? item.packedSize : parser.ReadLe32();
    item.dataOffset = offset + PREFIX_SIZE + size;
    if(!isName || item.dataOffset + item.packedSize > file.GetSize())
    {
        ThrowDamaged();
    }
    return item;
}

// The encryption of ARC: the password over and over
class NArcCipherSource final : public NByteSource
{
public:
    NArcCipherSource(NSourcePtr source, QByteArray password)
        : source(std::move(source))
        , password(std::move(password))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = this->source->Read(out, size);
        for(size_t index = 0; index < count; index++)
        {
            out[index] ^= static_cast<quint8>(this->password.at(this->position));
            this->position = (this->position + 1) % this->password.size();
        }
        return count;
    }

private:
    NSourcePtr source;
    QByteArray password;
    qsizetype position = 0;
};

NSourcePtr OpenItem(const NFileReaderPtr& file, const NArcItem& item, bool isEncrypted)
{
    NSourcePtr source = std::make_unique<NFileSource>(file, item.dataOffset, item.packedSize);
    if(isEncrypted)
    {
        source = std::make_unique<NArcCipherSource>(std::move(source), file->GetPassword().toLatin1());
    }
    bool hasRuns = false;
    switch(static_cast<NArcMethod>(item.method))
    {
    case NArcMethod::OLD_STORE:
    case NArcMethod::STORE:
        break;
    case NArcMethod::RUNS:
        hasRuns = true;
        break;
    case NArcMethod::SQUEEZE:
        source = std::make_unique<NSqueezeDecoder>(MakeInput(std::move(source)));
        hasRuns = true;
        break;
    case NArcMethod::CRUNCH:
    {
        NInputPtr input = MakeInput(std::move(source));
        if(input->ReadU8() != CRUNCH_BITS)
        {
            ThrowDamaged();
        }
        source = std::make_unique<NLzwDecoder>(std::move(input), NLzwStyle{ CRUNCH_BITS });
        hasRuns = true;
        break;
    }
    case NArcMethod::SQUASH:
        source = std::make_unique<NLzwDecoder>(MakeInput(std::move(source)), NLzwStyle{ CRUNCH_BITS + 1 });
        break;
    case NArcMethod::CRUSH:
        source = std::make_unique<NCrushDecoder>(MakeInput(std::move(source)));
        hasRuns = true;
        break;
    case NArcMethod::DISTILL:
        source = std::make_unique<NDistillDecoder>(MakeInput(std::move(source)));
        break;
    default:
        ThrowUnsupported(QStringLiteral("ARC %1").arg(item.method));
    }
    if(hasRuns)
    {
        source = std::make_unique<NRunDecoder>(MakeInput(std::move(source)));
    }
    source = std::make_unique<NChecksumSource>(std::move(source), item.size, std::make_unique<NCrc16Checksum>(item.crc));
    return source;
}

// Nothing in the archive says that there is a password, but crunched data always starts with the same byte.
bool IsEncrypted(const NFileReader& file, const std::vector<NArcItem>& items)
{
    const bool isEncrypted = std::ranges::any_of(items, [&file](const NArcItem& item)
                                                 {
                                                     return item.method == static_cast<quint8>(NArcMethod::CRUNCH) && item.packedSize > 0 && file.Peek(item.dataOffset, 1) != QByteArray(1, static_cast<char>(CRUNCH_BITS));
                                                 });
    return isEncrypted;
}

}

QStringList NArcFormat::GetSuffixes() const
{
    return { QStringLiteral("arc"), QStringLiteral("ark"), QStringLiteral("pak") };
}

bool NArcFormat::IsMatch(const NFileReader& file) const
{
    // The mark is only one byte, so look at the whole first entry.
    const QByteArray prefix = file.Peek(0, PREFIX_SIZE);
    if(prefix.size() < static_cast<qsizetype>(PREFIX_SIZE) || prefix.at(0) != static_cast<char>(ENTRY_MARK) || prefix.at(1) == '\0' || static_cast<quint8>(prefix.at(1)) > LAST_FILE_METHOD)
    {
        return false;
    }
    bool isMatch = false;
    try
    {
        const std::optional<NArcItem> item = ReadItem(file, 0);
        const quint64 end = item->dataOffset + item->packedSize;
        isMatch = end == file.GetSize() || file.Peek(end, 1) == QByteArray(1, static_cast<char>(ENTRY_MARK));
    }
    catch(const NArchiveError&)
    {
        isMatch = false;
    }
    return isMatch;
}

NArchiveReaderPtr NArcFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    std::vector<NArcItem> items;
    try
    {
        quint64 offset = 0;
        while(const std::optional<NArcItem> item = ReadItem(*file, offset))
        {
            offset = item->dataOffset + item->packedSize;
            if(item->method <= LAST_FILE_METHOD)
            {
                items.push_back(*item);
            }
        }
    }
    catch(const NArchiveError& error)
    {
        if(items.empty() || error.GetKind() != NArchiveErrorKind::DAMAGED)
        {
            throw;
        }
        reader->SetListError(error);
    }
    const bool isEncrypted = IsEncrypted(*file, items);
    for(const NArcItem& item : items)
    {
        NArchiveEntry entry;
        entry.path = NNameDecoder::Decode(item.name, 0, NNameDecoder::MS_DOS);
        entry.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
        entry.size = item.size;
        entry.modified = NTimeDecoder::FromDos(item.time);
        entry.isEncrypted = isEncrypted;
        reader->AddFile(std::move(entry), item.size, std::nullopt, [file, item, isEncrypted]
                        {
                            NSourcePtr source = OpenItem(file, item, isEncrypted);
                            return source;
                        });
    }
    return reader;
}

}
