#include "NInnoParser.h"

#include <QFileInfo>
#include <QRegularExpression>

#include "NArchiveError.h"
#include "NBzip2Decoder.h"
#include "NCallDecoder.h"
#include "NCrc32.h"
#include "NFileSource.h"
#include "NFuzzMode.h"
#include "NGamePack.h"
#include "NLzma2Decoder.h"
#include "NLzmaDecoder.h"
#include "NMemorySource.h"
#include "NProgramFile.h"
#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

const QByteArray TABLE_MAGIC = QByteArrayLiteral("rDlPtS");
const QByteArray SCRIPT_MAGIC = QByteArrayLiteral("Inno Setup Setup Data (");
const QByteArray CHUNK_MAGIC = QByteArrayLiteral("zlb\x1A");
constexpr quint64 SCRIPT_HEAD_SIZE = 64;
constexpr quint32 FIRST_VERSION = NInnoScript::MakeVersion(4, 0, 10);
constexpr quint32 LAST_VERSION = NInnoScript::MakeVersion(7, 2, 0);

void CheckCrc(quint32 expected, const QByteArray& data)
{
    const quint32 crc = NCrc32::Update(0, reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
    if(crc != expected && !IS_FUZZING)
    {
        ThrowDamaged();
    }
}

NSourcePtr OpenLzma(NSourcePtr source)
{
    const NInputPtr input = MakeInput(std::move(source));
    const NLzmaProps props = NLzmaProps::FromByte(input->ReadU8());
    const quint32 dictionarySize = input->ReadLe32();
    NSourcePtr result = std::make_unique<NLzmaDecoder>(input, props, dictionarySize, std::nullopt);
    return result;
}

}

NInnoParser::NInnoParser(NFileReaderPtr file)
    : file(std::move(file))
{
}

std::optional<NInnoParser::NPlaces> NInnoParser::FindData(const NFileReader& file)
{
    std::optional<NPlaces> places;
    if(file.Peek(0, static_cast<size_t>(SCRIPT_MAGIC.size())) == SCRIPT_MAGIC)
    {
        places = NPlaces(); // setup-0.bin, which some setup programs keep next to them
    }
    else
    {
        // Old programs have the place of the table in their first bytes, and the table can be at the end.
        constexpr quint64 POINTER_START = 0x30;
        constexpr size_t POINTER_SIZE = 12;
        const QByteArray pointer = file.Peek(POINTER_START, POINTER_SIZE);
        if(pointer.startsWith("Inno") && pointer.size() == static_cast<qsizetype>(POINTER_SIZE))
        {
            NByteParser parser(pointer);
            parser.Skip(sizeof(quint32));
            places = ReadPlaces(file, parser.ReadLe32());
        }
    }
    if(!places)
    {
        // The code of the program contains the same bytes, so check if they lead to the script.
        static_cast<void>(NProgramFile::FindArchive(file, TABLE_MAGIC, [&file, &places](quint64 offset)
                                                    {
                                                        places = ReadPlaces(file, offset);
                                                        return places.has_value();
                                                    }));
    }
    return places;
}

std::optional<NInnoParser::NPlaces> NInnoParser::ReadPlaces(const NFileReader& file, quint64 offset)
{
    constexpr size_t MAX_TABLE_SIZE = 80;
    constexpr quint64 MAGIC_SIZE = 12;
    constexpr quint64 PROGRAM_FIELDS = 4 * sizeof(quint32);
    constexpr quint64 LONG_PROGRAM_FIELDS = 2 * sizeof(quint64) + 2 * sizeof(quint32);
    constexpr quint32 LONG_KIND = 2;
    const QByteArray table = file.Peek(offset, MAX_TABLE_SIZE);
    const QByteArray kindBytes = table.mid(TABLE_MAGIC.size(), static_cast<qsizetype>(MAGIC_SIZE) - TABLE_MAGIC.size());
    const bool isNew = kindBytes == "\xCD\xE6\xD7{\x0B*";
    const bool isOld = kindBytes == "07\x87"
                                    "eVx";
    const bool isOldest = kindBytes == "06\x87"
                                       "eVx";
    std::optional<NPlaces> places;
    if(isNew || isOld || isOldest)
    {
        NByteParser parser(table);
        parser.Skip(MAGIC_SIZE);
        const bool isLong = isNew && parser.ReadLe32() >= LONG_KIND;
        parser.Skip(isLong ? LONG_PROGRAM_FIELDS : PROGRAM_FIELDS + (isOldest ? sizeof(quint32) : 0));
        NPlaces found;
        found.scriptStart = isLong ? parser.ReadLe64() : parser.ReadLe32();
        found.dataStart = isLong ? parser.ReadLe64() : parser.ReadLe32();
        if(file.Peek(found.scriptStart, static_cast<size_t>(SCRIPT_MAGIC.size())) == SCRIPT_MAGIC)
        {
            places = found;
        }
    }
    return places;
}

NArchiveReaderPtr NInnoParser::Parse()
{
    constexpr quint64 ENCRYPTION_SIZE = 53;
    const std::optional<NPlaces> found = FindData(*this->file);
    if(!found)
    {
        ThrowDamaged();
    }
    this->places = *found;
    ReadVersion(this->places.scriptStart);
    quint64 offset = this->places.scriptStart + SCRIPT_HEAD_SIZE;
    NEncryption encryption;
    const bool hasEncryption = this->version >= NInnoScript::MakeVersion(6, 5, 0);
    if(hasEncryption)
    {
        encryption = ReadEncryption(offset);
        offset += ENCRYPTION_SIZE;
    }
    auto cipher = std::make_shared<NInnoCipher>(this->file, encryption.check, this->version, this->isUnicode);
    NInnoScript script(this->version, this->isUnicode);
    const QByteArray fileBlock = ReadBlock(offset, encryption.isAll ? cipher.get() : nullptr, NInnoCipher::FILE_BLOCK);
    const QByteArray locationBlock = ReadBlock(offset, encryption.isAll ? cipher.get() : nullptr, NInnoCipher::LOCATION_BLOCK);
    try
    {
        script.ReadFiles(fileBlock);
        script.ReadLocations(locationBlock);
    }
    catch(const NArchiveError&)
    {
        if(this->version > LAST_VERSION)
        {
            ThrowUnsupported(this->versionText); // newer than this app
        }
        throw;
    }
    if(!hasEncryption)
    {
        cipher = std::make_shared<NInnoCipher>(this->file, script.GetPasswordCheck(), this->version, this->isUnicode);
    }
    if(this->places.dataStart == 0)
    {
        AddSlices(script);
    }
    NArchiveReaderPtr reader = ListFiles(script, cipher);
    return reader;
}

void NInnoParser::ReadVersion(quint64 offset)
{
    static const QRegularExpression PATTERN(QStringLiteral("\\((\\d{1,2})\\.(\\d{1,2})\\.(\\d{1,2})(?:\\.(\\d{1,2}))?\\)"));
    const QByteArray head = this->file->ReadBlock(offset, SCRIPT_HEAD_SIZE);
    const QRegularExpressionMatch match = PATTERN.match(QString::fromLatin1(head.left(head.indexOf('\0'))));
    if(!match.hasMatch())
    {
        ThrowDamaged();
    }
    this->version = NInnoScript::MakeVersion(match.captured(1).toUInt(), match.captured(2).toUInt(), match.captured(3).toUInt(), match.captured(4).toUInt());
    this->versionText = QStringLiteral("Inno Setup ") + match.captured(0).sliced(1).chopped(1);
    this->isUnicode = this->version >= NInnoScript::MakeVersion(6, 3, 0) || head.toLower().contains("(u)");
    if(this->version < FIRST_VERSION)
    {
        ThrowUnsupported(this->versionText);
    }
}

NInnoParser::NEncryption NInnoParser::ReadEncryption(quint64 offset) const
{
    constexpr quint64 SIZE = 49;
    constexpr quint64 SALT_SIZE = 16;
    constexpr quint64 NONCE_SIZE = 24;
    constexpr quint8 ALL = 2;
    NByteParser head(this->file->ReadBlock(offset, sizeof(quint32) + SIZE));
    const quint32 crc = head.ReadLe32();
    const QByteArray data = head.ReadBytes(SIZE);
    CheckCrc(crc, data);
    NByteParser parser(data);
    NEncryption encryption;
    encryption.isAll = parser.ReadU8() == ALL;
    encryption.check.salt = parser.ReadBytes(SALT_SIZE);
    encryption.check.rounds = static_cast<int>(parser.ReadLe32());
    encryption.check.nonce = parser.ReadBytes(NONCE_SIZE);
    encryption.check.expected = parser.ReadBytes(sizeof(quint32));
    return encryption;
}

QByteArray NInnoParser::ReadBlock(quint64& offset, NInnoCipher* cipher, quint32 number) const
{
    constexpr quint64 PIECE_SIZE = 4096; // each with a checksum
    constexpr quint64 MAX_STORED_SIZE = 256 * 1024 * 1024;
    constexpr quint64 MAX_SIZE = 1024 * 1024 * 1024;
    const bool isLong = this->version >= NInnoScript::MakeVersion(6, 7, 0);
    const quint64 headSize = (isLong ? sizeof(quint64) : sizeof(quint32)) + 1;
    NByteParser head(this->file->ReadBlock(offset, sizeof(quint32) + headSize));
    const quint32 crc = head.ReadLe32();
    const QByteArray headData = head.ReadBytes(headSize);
    CheckCrc(crc, headData);
    NByteParser fields(headData);
    const quint64 storedSize = isLong ? fields.ReadLe64() : fields.ReadLe32();
    const bool isPacked = fields.ReadU8() != 0;
    offset += sizeof(quint32) + headSize;
    if(storedSize > MAX_STORED_SIZE)
    {
        ThrowDamaged();
    }
    NByteParser pieces(this->file->ReadBlock(offset, storedSize));
    offset += storedSize;
    QByteArray stored;
    while(pieces.GetLeft() > 0)
    {
        const quint32 pieceCrc = pieces.ReadLe32();
        const QByteArray piece = pieces.ReadBytes(std::min(PIECE_SIZE, pieces.GetLeft()));
        CheckCrc(pieceCrc, piece);
        stored += piece;
    }
    NSourcePtr source = std::make_unique<NMemorySource>(stored);
    if(cipher != nullptr)
    {
        source = cipher->Open(std::move(source), 0, number);
    }
    if(isPacked)
    {
        source = this->version >= NInnoScript::MakeVersion(4, 1, 6) ? OpenLzma(std::move(source)) : NGamePack::OpenZlib(std::move(source));
    }
    const QByteArray data = NGamePack::ReadAll(*source, MAX_SIZE);
    return data;
}

// Adds the files next to the program, so that all slices are one long file.
void NInnoParser::AddSlices(const NInnoScript& script) const
{
    constexpr quint32 MAX_SLICES = 10'000;
    constexpr quint32 LETTER_COUNT = 26;
    quint32 count = 0;
    for(const NInnoScript::NLocation& location : script.GetLocations())
    {
        count = std::max(count, location.lastSlice + 1);
    }
    const quint32 perDisk = script.GetSlicesPerDisk();
    if(count > MAX_SLICES || perDisk == 0 || perDisk > LETTER_COUNT)
    {
        ThrowDamaged();
    }
    QString prefix = QFileInfo(this->file->GetPath()).completeBaseName();
    if(this->places.scriptStart == 0 && prefix.endsWith(QStringLiteral("-0")))
    {
        prefix.chop(2);
    }
    const quint64 headSize = this->version >= NInnoScript::MakeVersion(6, 5, 2) ? 2 * sizeof(quint64) : sizeof(quint64) + sizeof(quint32);
    for(quint32 slice = 0; slice < count; slice++)
    {
        QString name = prefix + QStringLiteral("-%1").arg(slice / perDisk + 1);
        if(perDisk > 1)
        {
            name += QLatin1Char(static_cast<char>('a' + slice % perDisk));
        }
        const QString path = NGamePack::GetNeighbor(*this->file, name + QStringLiteral(".bin"));
        if(this->file->GetPath().isEmpty() || !QFileInfo::exists(path))
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, name + QStringLiteral(".bin"));
        }
        this->file->AddPart(path, headSize);
    }
}

NInnoParser::NChunk NInnoParser::MakeChunk(const NInnoScript& script, const NInnoScript::NLocation& location, const NInnoCipherPtr& cipher) const
{
    NChunk chunk;
    quint64 sliceStart = this->places.dataStart;
    if(sliceStart == 0)
    {
        const quint64 headSize = this->version >= NInnoScript::MakeVersion(6, 5, 2) ? 2 * sizeof(quint64) : sizeof(quint64) + sizeof(quint32);
        sliceStart = this->file->GetPartStart(location.firstSlice + size_t{ 1 }) - headSize;
    }
    const quint64 fileSize = this->file->GetSize();
    if(location.chunkStart > fileSize || sliceStart > fileSize - location.chunkStart || location.chunkSize > fileSize)
    {
        ThrowDamaged();
    }
    chunk.start = sliceStart + location.chunkStart;
    chunk.size = location.chunkSize;
    chunk.sliceStart = location.chunkStart;
    chunk.slice = location.firstSlice;
    chunk.method = location.isPacked ? script.GetMethod() : NInnoScript::NMethod::STORED;
    chunk.cipher = location.isEncrypted ? cipher : nullptr;
    return chunk;
}

NSourcePtr NInnoParser::OpenChunk(const NFileReaderPtr& file, const NChunk& chunk)
{
    using NMethod = NInnoScript::NMethod;
    constexpr quint64 SALT_SIZE = 8; // of the old encryption. Newer data is followed by something else, which is not read.
    const quint64 magicSize = static_cast<quint64>(CHUNK_MAGIC.size());
    if(file->Peek(chunk.start, magicSize) != CHUNK_MAGIC)
    {
        ThrowDamaged();
    }
    NSourcePtr source = std::make_unique<NFileSource>(file, chunk.start + magicSize, chunk.size + (chunk.cipher != nullptr ? SALT_SIZE : 0));
    if(chunk.cipher != nullptr)
    {
        source = chunk.cipher->Open(std::move(source), chunk.sliceStart, chunk.slice);
    }
    switch(chunk.method)
    {
    case NMethod::STORED:
    {
        break;
    }
    case NMethod::ZLIB:
    {
        source = NGamePack::OpenZlib(std::move(source));
        break;
    }
    case NMethod::BZIP2:
    {
        source = std::make_unique<NBzip2Decoder>(MakeInput(std::move(source)));
        break;
    }
    case NMethod::LZMA:
    {
        source = OpenLzma(std::move(source));
        break;
    }
    case NMethod::LZMA2:
    {
        const NInputPtr input = MakeInput(std::move(source));
        const quint32 dictionarySize = NLzma2Decoder::GetDictionarySize(input->ReadU8());
        source = std::make_unique<NLzma2Decoder>(input, dictionarySize);
        break;
    }
    case NMethod::ZSTD:
    {
        source = std::make_unique<NZstdDecoder>(MakeInput(std::move(source)));
        break;
    }
    }
    return source;
}

quint64 NInnoParser::GetMemory(const NFileReader& file, const NChunk& chunk)
{
    constexpr size_t HEAD_SIZE = 5;
    constexpr quint8 MAX_LZMA2_SIZE = 40;
    const QByteArray head = file.Peek(chunk.start + static_cast<quint64>(CHUNK_MAGIC.size()), HEAD_SIZE);
    quint64 memory = 0;
    if(chunk.cipher == nullptr && head.size() == static_cast<qsizetype>(HEAD_SIZE))
    {
        NByteParser parser(head);
        const quint8 first = parser.ReadU8();
        if(chunk.method == NInnoScript::NMethod::LZMA)
        {
            memory = parser.ReadLe32();
        }
        else if(chunk.method == NInnoScript::NMethod::LZMA2 && first <= MAX_LZMA2_SIZE)
        {
            memory = NLzma2Decoder::GetDictionarySize(first);
        }
    }
    return memory;
}

NArchiveReaderPtr NInnoParser::ListFiles(const NInnoScript& script, const NInnoCipherPtr& cipher) const
{
    const std::vector<NInnoScript::NLocation>& locations = script.GetLocations();
    std::vector<NInnoScript::NFile> files = script.GetFiles();
    std::ranges::stable_sort(files, {}, [&locations](const NInnoScript::NFile& file)
                             {
                                 const NInnoScript::NLocation& location = locations[file.location];
                                 return std::tuple(location.firstSlice, location.chunkStart, location.offset, file.location);
                             });

    NCallKind callKind = NCallKind::SIGNED_BLOCK;
    if(this->version < NInnoScript::MakeVersion(5, 3, 9))
    {
        callKind = this->version < NInnoScript::MakeVersion(5, 2, 0) ? NCallKind::STREAM : NCallKind::BLOCK;
    }
    auto reader = std::make_unique<NPackedReader>();
    const NInnoScript::NLocation* last = nullptr;
    for(const NInnoScript::NFile& file : files)
    {
        const NInnoScript::NLocation& location = locations[file.location];
        NArchiveEntry entry;
        entry.path = MakePath(file.path);
        entry.size = static_cast<qint64>(location.size);
        entry.modified = location.modified;
        entry.isEncrypted = location.isEncrypted;
        if(last == &location)
        {
            // The same file at another place
            entry.isHardLink = true;
            entry.linkTarget = reader->GetEntries().constLast().isHardLink ? reader->GetEntries().constLast().linkTarget : reader->GetEntries().constLast().path;
            reader->AddEntry(std::move(entry));
            continue;
        }
        const bool isSameChunk = last != nullptr && last->firstSlice == location.firstSlice && last->chunkStart == location.chunkStart && last->offset + last->size <= location.offset;
        if(!isSameChunk)
        {
            const NChunk chunk = MakeChunk(script, location, cipher);
            reader->AddStream([file = this->file, chunk]
                              {
                                  NSourcePtr source = OpenChunk(file, chunk);
                                  return source;
                              },
                              GetMemory(*this->file, chunk));
        }
        NPackedFile packed;
        packed.offset = location.offset;
        packed.size = location.size;
        packed.crc = location.crc;
        packed.hash = location.hash;
        if(location.isCode)
        {
            packed.filter = [callKind](NByteSource& data)
            {
                NSourcePtr source = std::make_unique<NCallDecoder>(data, callKind);
                return source;
            };
        }
        reader->AddFile(std::move(entry), std::move(packed));
        last = &location;
    }
    return reader;
}

// Turns "{app}\Docs\{{1}.txt" into "Docs/{1}.txt". Other folders keep their names, such as "{sys}".
QString NInnoParser::MakePath(const QString& name)
{
    const QString appFolder = QStringLiteral("{app}");
    const QString special = QStringLiteral(":*?\"<>|");
    QString path;
    int depth = 0;
    for(qsizetype index = 0; index < name.size(); index++)
    {
        const QChar letter = name.at(index);
        if(letter == QLatin1Char('{') && index + 1 < name.size() && name.at(index + 1) == letter)
        {
            path += letter; // written twice if it does not start a name
            index++;
            continue;
        }
        depth += letter == QLatin1Char('{') ? 1 : 0;
        depth -= letter == QLatin1Char('}') && depth > 0 ? 1 : 0;
        if(letter == QLatin1Char('\\') || letter == QLatin1Char('/'))
        {
            path += depth == 0 ? QLatin1Char('/') : QLatin1Char('_');
        }
        else
        {
            path += depth > 0 && special.contains(letter) ? QLatin1Char('_') : letter;
        }
    }
    if(path.startsWith(appFolder + QLatin1Char('/')))
    {
        path = path.sliced(appFolder.size() + 1);
    }
    path = path.isEmpty() ? QStringLiteral("unins000.exe") : NGamePack::CleanPath(path); // old programs give no name to the uninstaller
    return path;
}

}
