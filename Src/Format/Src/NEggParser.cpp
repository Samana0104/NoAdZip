#include "NEggParser.h"

#include <QHash>
#include <QRegularExpression>

#include "NAzoDecoder.h"
#include "NBzip2Decoder.h"
#include "NEntrySource.h"
#include "NFileSource.h"
#include "NInflateDecoder.h"
#include "NLzmaDecoder.h"
#include "NNameDecoder.h"
#include "NSaltedSource.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"
#include "NZipCryptoSource.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC_ARCHIVE = 0x41474745; // "EGGA"
constexpr quint32 MAGIC_SPLIT = 0x24F5A262;
constexpr quint32 MAGIC_SOLID = 0x24E5A060;
constexpr quint32 MAGIC_FILE = 0x0A8590E3;
constexpr quint32 MAGIC_NAME = 0x0A8591AC;
constexpr quint32 MAGIC_BLOCK = 0x02B50C13;
constexpr quint32 MAGIC_ENCRYPTION = 0x08D1470F;
constexpr quint32 MAGIC_WINDOWS = 0x2C86950B;
constexpr quint32 MAGIC_POSIX = 0x1EE922E5;
constexpr quint32 MAGIC_COMMENT = 0x04C63672;
constexpr quint32 MAGIC_DUMMY = 0x07463307;
constexpr quint32 MAGIC_END = 0x08E28222;

constexpr size_t HEADER_READ_SIZE = 128 * 1024; // enough for the header of any file

constexpr quint8 FLAG_LONG_SIZE = 0x01;
constexpr quint8 WINDOWS_DIRECTORY = 0x80;

enum class NEggMethod : quint8
{
    STORE = 0,
    DEFLATE = 1,
    BZIP2 = 2,
    AZO = 3,
    LZMA = 4
};

enum class NEggCipher : quint8
{
    ZIP = 0,
    AES_128 = 1,
    AES_256 = 2,
    LEA_128 = 5,
    LEA_256 = 6
};

NSourcePtr Decrypt(NSourcePtr source, quint64 size, const NEggEncryption& encryption, const QString& password)
{
    const NEggCipher cipher = static_cast<NEggCipher>(encryption.method);
    switch(cipher)
    {
    case NEggCipher::ZIP:
        source = std::make_unique<NZipCryptoSource>(std::move(source), password.toUtf8(), encryption.head, static_cast<quint8>(encryption.tail.back()));
        break;
    case NEggCipher::AES_128:
    case NEggCipher::AES_256:
    case NEggCipher::LEA_128:
    case NEggCipher::LEA_256:
    {
        const bool isAes = cipher == NEggCipher::AES_128 || cipher == NEggCipher::AES_256;
        NSaltedSource::NSettings settings;
        settings.kind = isAes ? NSaltedSource::NCipherKind::AES : NSaltedSource::NCipherKind::LEA;
        settings.salt = encryption.head.chopped(NSaltedSource::CHECK_SIZE);
        settings.keySize = 2 * settings.salt.size();
        settings.check = encryption.head.last(NSaltedSource::CHECK_SIZE);
        settings.mac = encryption.tail;
        source = std::make_unique<NSaltedSource>(std::move(source), size, password.toUtf8(), settings);
        break;
    }
    default:
        ThrowUnsupported(QStringLiteral("EGG cipher %1").arg(encryption.method));
    }
    return source;
}

// The blocks of an encrypted file. The encryption goes through all of them, so they can only be read in order.
class NEncryptedBlocks final : public NByteSource
{
public:
    NEncryptedBlocks(const NFileReaderPtr& file, std::vector<NEggBlock> blocks, const NEggEncryption& encryption)
        : blocks(std::move(blocks))
    {
        std::vector<NExtent> extents;
        quint64 size = 0;
        for(const NEggBlock& block : this->blocks)
        {
            extents.push_back({ block.offset, block.packedSize });
            size += block.packedSize;
        }
        this->packed = Decrypt(std::make_unique<NFileSource>(file, std::move(extents)), size, encryption, file->GetPassword());
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        size_t count = 0;
        while(count == 0 && this->index < this->blocks.size())
        {
            if(!this->current)
            {
                const NEggBlock& block = this->blocks[this->index];
                this->part = std::make_unique<NEntrySource>(*this->packed, block.packedSize, std::nullopt);
                this->unpacked = block.Open(std::make_unique<NPart>(*this->part));
                this->current = std::make_unique<NEntrySource>(*this->unpacked, block.size, block.crc);
            }
            count = this->current->Read(out, size);
            if(count == 0)
            {
                this->current.reset();
                this->unpacked.reset();
                this->part->SkipRest();
                this->index++;
            }
        }
        return count;
    }

private:
    // Lets a decoder own what is only borrowed.
    class NPart final : public NByteSource
    {
    public:
        explicit NPart(NByteSource& source)
            : source(source)
        {
        }
        [[nodiscard]] size_t Read(quint8* out, size_t size) override
        {
            const size_t count = this->source.Read(out, size);
            return count;
        }

    private:
        NByteSource& source;
    };

    std::vector<NEggBlock> blocks;
    size_t index = 0;
    NSourcePtr packed;
    std::unique_ptr<NEntrySource> part;
    NSourcePtr unpacked;
    std::unique_ptr<NEntrySource> current;
};

}

NSourcePtr NEggBlock::Open(const NFileReaderPtr& file) const
{
    NSourcePtr source = Open(std::make_unique<NFileSource>(file, this->offset, this->packedSize));
    return source;
}

NSourcePtr NEggBlock::Open(NSourcePtr packed) const
{
    NSourcePtr source = std::move(packed);
    switch(static_cast<NEggMethod>(this->method))
    {
    case NEggMethod::STORE:
        break;
    case NEggMethod::DEFLATE:
        source = std::make_unique<NInflateDecoder>(MakeInput(std::move(source)));
        break;
    case NEggMethod::BZIP2:
        source = std::make_unique<NBzip2Decoder>(MakeInput(std::move(source)));
        break;
    case NEggMethod::AZO:
        source = std::make_unique<NAzoDecoder>(MakeInput(std::move(source)));
        break;
    case NEggMethod::LZMA:
    {
        // The same header as in zip: version, size of the settings, settings
        const NInputPtr input = MakeInput(std::move(source));
        input->Skip(2 * sizeof(quint16));
        const NLzmaProps props = NLzmaProps::FromByte(input->ReadU8());
        const quint32 dictionarySize = std::min(input->ReadLe32(), this->size);
        source = std::make_unique<NLzmaDecoder>(input, props, dictionarySize, this->size);
        break;
    }
    default:
        ThrowUnsupported(QStringLiteral("EGG %1").arg(this->method));
    }
    return source;
}

NEggParser::NEggParser(NFileReaderPtr file)
    : file(std::move(file))
{
}

bool NEggParser::IsMatch(const NFileReader& file)
{
    return file.Peek(0, sizeof(quint32)) == "EGGA";
}

NArchiveReaderPtr NEggParser::Parse()
{
    const NVolume first = ReadVolume(*this->file);
    this->isSolid = first.isSolid;
    this->offset = first.headerSize;
    if(first.previousId != 0 || first.nextId != 0)
    {
        JoinVolumes(first);
    }

    auto reader = std::make_unique<NPackedReader>();
    try
    {
        ReadItems();
    }
    catch(const NArchiveError& error)
    {
        if(this->files.empty() || error.GetKind() != NArchiveErrorKind::DAMAGED)
        {
            throw;
        }
        reader->SetListError(error);
    }
    AddFiles(*reader);
    return reader;
}

QByteArray NEggParser::ReadField(NByteParser& parser, quint8& flags)
{
    flags = parser.ReadU8();
    const quint32 size = (flags & FLAG_LONG_SIZE) != 0 ? parser.ReadLe32() : parser.ReadLe16();
    const QByteArray data = parser.ReadBytes(size);
    return data;
}

NEggParser::NVolume NEggParser::ReadVolume(const NFileReader& file)
{
    NByteParser parser(file.Peek(0, HEADER_READ_SIZE));
    if(parser.ReadLe32() != MAGIC_ARCHIVE)
    {
        ThrowDamaged();
    }
    NVolume volume;
    parser.Skip(sizeof(quint16)); // version
    volume.id = parser.ReadLe32();
    parser.Skip(sizeof(quint32));
    quint32 magic = parser.ReadLe32();
    while(magic != MAGIC_END)
    {
        quint8 flags = 0;
        NByteParser field(ReadField(parser, flags));
        if(magic == MAGIC_SPLIT)
        {
            volume.previousId = field.ReadLe32();
            volume.nextId = field.ReadLe32();
        }
        else if(magic == MAGIC_SOLID)
        {
            volume.isSolid = true;
        }
        else if(magic != MAGIC_DUMMY && magic != MAGIC_COMMENT && magic != MAGIC_ENCRYPTION)
        {
            ThrowDamaged();
        }
        magic = parser.ReadLe32();
    }
    volume.headerSize = parser.GetPos();
    return volume;
}

void NEggParser::JoinVolumes(NVolume volume)
{
    constexpr int MAX_VOLUMES = 10000;
    static const QRegularExpression PATTERN(QStringLiteral("^(.*\\.vol)\\d+(\\.egg)$"), QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = PATTERN.match(this->file->GetPath());
    const auto throwMissing = [](const QString& path)
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, path.section(QLatin1Char('/'), -1));
    };
    if(!match.hasMatch())
    {
        throwMissing(QStringLiteral("vol1.egg"));
    }
    this->file->Clear();
    quint32 previousId = 0;
    bool isLast = false;
    for(int number = 1; number <= MAX_VOLUMES && !isLast; number++)
    {
        const QString path = match.captured(1) + QString::number(number) + match.captured(2);
        if(!QFile::exists(path))
        {
            throwMissing(path);
        }
        volume = ReadVolume(NFileReader(path));
        if(volume.previousId != previousId)
        {
            throwMissing(path); // the file belongs to another archive
        }
        this->file->AddPart(path, volume.headerSize);
        this->isSolid = this->isSolid || volume.isSolid;
        previousId = volume.id;
        isLast = volume.nextId == 0;
    }
    this->offset = 0;
}

void NEggParser::ReadItems()
{
    bool isFinished = false;
    while(!isFinished && this->offset + sizeof(quint32) <= this->file->GetSize())
    {
        NByteParser parser(this->file->ReadBlock(this->offset, sizeof(quint32)));
        const quint32 magic = parser.ReadLe32();
        this->offset += sizeof(quint32);
        switch(magic)
        {
        case MAGIC_FILE:
            ReadFileHeader();
            break;
        case MAGIC_BLOCK:
            ReadBlock();
            break;
        case MAGIC_COMMENT:
        case MAGIC_DUMMY:
        {
            quint8 flags = 0;
            NByteParser field(this->file->Peek(this->offset, HEADER_READ_SIZE));
            static_cast<void>(ReadField(field, flags));
            this->offset += field.GetPos();
            break;
        }
        case MAGIC_END:
            isFinished = true;
            break;
        default:
            ThrowDamaged();
        }
    }
}

void NEggParser::ReadFileHeader()
{
    NByteParser parser(this->file->Peek(this->offset, HEADER_READ_SIZE));
    NEggFile eggFile;
    eggFile.id = parser.ReadLe32();
    eggFile.size = parser.ReadLe64();
    quint32 magic = parser.ReadLe32();
    while(magic != MAGIC_END)
    {
        if(magic == MAGIC_NAME)
        {
            ReadName(eggFile, parser);
            magic = parser.ReadLe32();
            continue;
        }
        quint8 flags = 0;
        NByteParser field(ReadField(parser, flags));
        switch(magic)
        {
        case MAGIC_WINDOWS:
            eggFile.entry.modified = NTimeDecoder::FromFileTime(field.ReadLe64());
            eggFile.entry.isDirectory = (field.ReadU8() & WINDOWS_DIRECTORY) != 0;
            break;
        case MAGIC_POSIX:
        {
            const NUnixMode mode(field.ReadLe32());
            field.Skip(2 * sizeof(quint32)); // owner
            eggFile.entry.modified = NTimeDecoder::FromUnix(static_cast<qint64>(field.ReadLe64()));
            eggFile.entry.isDirectory = mode.IsDirectory();
            eggFile.entry.isExecutable = mode.IsExecutable();
            eggFile.entry.isLinkData = mode.IsSymLink();
            break;
        }
        case MAGIC_ENCRYPTION:
            eggFile.encryption = ReadEncryption(field);
            eggFile.entry.isEncrypted = true;
            break;
        case MAGIC_COMMENT:
        case MAGIC_DUMMY:
            break;
        default:
            ThrowDamaged();
        }
        magic = parser.ReadLe32();
    }
    this->offset += parser.GetPos();
    this->files.push_back(std::move(eggFile));
}

NEggEncryption NEggParser::ReadEncryption(NByteParser& parser)
{
    constexpr quint64 CHECK_SIZE = NSaltedSource::CHECK_SIZE;
    NEggEncryption encryption;
    encryption.method = parser.ReadU8();
    switch(static_cast<NEggCipher>(encryption.method))
    {
    case NEggCipher::ZIP:
        encryption.head = parser.ReadBytes(NZipCryptoSource::HEADER_SIZE);
        encryption.tail = parser.ReadBytes(sizeof(quint32));
        break;
    case NEggCipher::AES_128:
    case NEggCipher::LEA_128:
        encryption.head = parser.ReadBytes(8 + CHECK_SIZE);
        encryption.tail = parser.ReadBytes(NSaltedSource::MAC_SIZE);
        break;
    case NEggCipher::AES_256:
    case NEggCipher::LEA_256:
        encryption.head = parser.ReadBytes(16 + CHECK_SIZE);
        encryption.tail = parser.ReadBytes(NSaltedSource::MAC_SIZE);
        break;
    default:
        break;
    }
    return encryption;
}

void NEggParser::ReadName(NEggFile& file, NByteParser& parser)
{
    // The size counts only the name, not the code page and the parent in front of it.
    constexpr quint8 FLAG_ENCRYPTED = 0x04;
    constexpr quint8 FLAG_CODE_PAGE = 0x08;
    constexpr quint8 FLAG_PARENT = 0x10;
    const quint8 flags = parser.ReadU8();
    const quint32 size = (flags & FLAG_LONG_SIZE) != 0 ? parser.ReadLe32() : parser.ReadLe16();
    const unsigned codePage = (flags & FLAG_CODE_PAGE) != 0 ? parser.ReadLe16() : 0;
    if((flags & FLAG_PARENT) != 0)
    {
        file.parentId = parser.ReadLe32();
    }
    if((flags & FLAG_ENCRYPTED) != 0)
    {
        file.isNameEncrypted = true;
    }
    file.entry.path = NNameDecoder::Decode(parser.ReadBytes(size), codePage);
    file.entry.path.replace(QLatin1Char('\\'), QLatin1Char('/'));
}

void NEggParser::ReadBlock()
{
    constexpr quint64 BLOCK_HEADER_SIZE = 18;
    NByteParser parser(this->file->ReadBlock(this->offset, BLOCK_HEADER_SIZE));
    NEggBlock block;
    block.method = parser.ReadU8();
    parser.Skip(1);
    block.size = parser.ReadLe32();
    block.packedSize = parser.ReadLe32();
    block.crc = parser.ReadLe32();
    if(parser.ReadLe32() != MAGIC_END || (!this->isSolid && this->files.empty()))
    {
        ThrowDamaged();
    }
    block.offset = this->offset + BLOCK_HEADER_SIZE;
    this->offset = block.offset + block.packedSize;
    std::vector<NEggBlock>& target = this->isSolid ? this->solidBlocks : this->files.back().blocks;
    target.push_back(block);
}

QString NEggParser::GetPath(const NEggFile& eggFile) const
{
    // Names can be relative to another entry.
    constexpr int MAX_DEPTH = 256;
    QString path = eggFile.entry.path;
    std::optional<quint32> parentId = eggFile.parentId;
    for(int depth = 0; parentId && depth < MAX_DEPTH; depth++)
    {
        const auto parent = std::ranges::find(this->files, *parentId, &NEggFile::id);
        if(parent == this->files.end())
        {
            break;
        }
        path = parent->entry.path + QLatin1Char('/') + path;
        parentId = parent->parentId;
    }
    return path;
}

std::vector<NStreamPart> NEggParser::MakeParts(const std::vector<NEggBlock>& blocks) const
{
    std::vector<NStreamPart> parts;
    for(const NEggBlock& block : blocks)
    {
        parts.push_back({ [file = this->file, block]
                          {
                              NSourcePtr source = block.Open(file);
                              return source;
                          },
                          block.size, block.crc });
    }
    return parts;
}

void NEggParser::AddFiles(NPackedReader& reader)
{
    const auto openParts = [](std::vector<NStreamPart> parts)
    {
        return [parts = std::move(parts)]
        {
            NSourcePtr source = NJoinedSource::OpenParallel(parts);
            return source;
        };
    };
    const bool isEncrypted = std::ranges::any_of(this->files, [](const NEggFile& eggFile)
                                                 {
                                                     return eggFile.encryption.has_value();
                                                 });
    const bool isNameEncrypted = std::ranges::any_of(this->files, &NEggFile::isNameEncrypted);
    if(isNameEncrypted || (this->isSolid && isEncrypted))
    {
        ThrowUnsupported(QStringLiteral("EGG solid cipher"));
    }
    if(this->isSolid)
    {
        reader.AddStream(openParts(MakeParts(this->solidBlocks)));
    }
    quint64 position = 0;
    for(const NEggFile& eggFile : this->files)
    {
        NArchiveEntry entry = eggFile.entry;
        entry.path = GetPath(eggFile);
        entry.size = static_cast<qint64>(eggFile.size);
        if(entry.isDirectory)
        {
            reader.AddEntry(std::move(entry));
        }
        else if(this->isSolid)
        {
            reader.AddFile(std::move(entry), NPackedFile{ position, eggFile.size, std::nullopt, {}, {} });
            position += eggFile.size;
        }
        else if(eggFile.encryption)
        {
            reader.AddFile(std::move(entry), eggFile.size, std::nullopt, [archive = this->file, blocks = eggFile.blocks, encryption = *eggFile.encryption]
                           {
                               NSourcePtr source = std::make_unique<NEncryptedBlocks>(archive, blocks, encryption);
                               return source;
                           });
        }
        else
        {
            reader.AddFile(std::move(entry), eggFile.size, std::nullopt, openParts(MakeParts(eggFile.blocks)));
        }
    }
}

}
