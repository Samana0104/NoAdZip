#include "NShieldFormat.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NPeParser.h"
#include "NShieldCabinet.h"
#include "NUniquePaths.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAX_FILES = 100'000;
constexpr qsizetype MARK_SIZE = 14;
constexpr QByteArrayView FILE_MARK{ "InstallShield", MARK_SIZE };
constexpr QByteArrayView STREAM_MARK{ "ISSetupStream", MARK_SIZE };

// One file behind a setup program
struct NSetupFile
{
    QString path;
    NFileReaderPtr data;
    bool isPacked = false; // with zlib
};

// Undoes how the bytes of a file are changed. The key is the name of the file.
NFileReaderPtr Unmix(const NFileReaderPtr& file, const QByteArray& name, const bool hasBlocks)
{
    constexpr std::array<quint8, 4> MASK{ 0x13, 0x35, 0x86, 0x07 };
    std::vector<quint8> key;
    for(const char letter : name)
    {
        key.push_back(static_cast<quint8>(letter) ^ MASK[key.size() % MASK.size()]);
    }
    if(key.empty())
    {
        ThrowDamaged();
    }
    const auto read = [file, key, hasBlocks](const quint64 offset, quint8* const out, const size_t size)
    {
        constexpr quint64 BLOCK = 1024; // The key starts again here.
        constexpr int HALF = 4;
        const size_t count = file->ReadAt(offset, out, size);
        for(size_t index = 0; index < count; index++)
        {
            const quint64 place = hasBlocks ? (offset + index) % BLOCK : offset + index;
            out[index] = static_cast<quint8>(~(key[place % key.size()] ^ std::rotl(out[index], HALF)));
        }
        return count;
    };
    NFileReaderPtr plain = std::make_shared<NFileReader>(file, file->GetSize(), read);
    return plain;
}

NFileReaderPtr Cut(const NFileReaderPtr& file, const quint64 offset, const quint64 size)
{
    if(offset > file->GetSize() || size > file->GetSize() - offset)
    {
        ThrowDamaged();
    }
    NFileReaderPtr part = std::make_shared<NFileReader>(file, std::vector<NExtent>{ { offset, size } });
    return part;
}

// A list with a mark at its start, as newer versions write it
std::vector<NSetupFile> ReadMarked(const NFileReaderPtr& file, quint64 pos)
{
    constexpr quint64 HEAD_SIZE = 46;
    constexpr quint64 NAME_SIZE = 260;
    constexpr quint64 FILE_SIZE = 312;
    constexpr quint64 STREAM_SIZE = 24;
    constexpr quint64 MAX_NAME = 65536;
    constexpr quint32 LONG_KIND = 4;
    constexpr quint32 IS_MIXED = 2;
    constexpr quint32 IS_MIXED_IN_BLOCKS = 4;
    const bool isStream = file->Peek(pos, MARK_SIZE) == STREAM_MARK;
    NByteParser head(file->ReadBlock(pos, HEAD_SIZE));
    head.Skip(MARK_SIZE);
    const quint16 count = head.ReadLe16();
    const quint32 kind = head.ReadLe32();
    pos += HEAD_SIZE;
    std::vector<NSetupFile> files;
    for(quint16 index = 0; index < count; index++)
    {
        QByteArray name;
        NByteParser item(file->ReadBlock(pos, isStream ? STREAM_SIZE : FILE_SIZE));
        pos += isStream ? STREAM_SIZE : FILE_SIZE;
        quint32 nameSize = 0;
        if(isStream)
        {
            nameSize = item.ReadLe32();
        }
        else
        {
            name = NGamePack::ReadName(item, NAME_SIZE);
        }
        const quint32 flags = item.ReadLe32();
        item.Skip(isStream ? sizeof(quint16) : sizeof(quint32));
        const quint32 size = item.ReadLe32();
        item.Skip(sizeof(quint64));
        NSetupFile entry;
        entry.isPacked = item.ReadLe16() != 0;
        if(isStream)
        {
            pos += kind == LONG_KIND ? STREAM_SIZE : 0;
            const QByteArray wide = file->ReadBlock(pos, std::min<quint64>(nameSize, MAX_NAME));
            pos += nameSize;
            for(qsizetype place = 0; place + 1 < wide.size(); place += sizeof(char16_t))
            {
                entry.path += QChar(qFromLittleEndian<quint16>(wide.constData() + place));
            }
            entry.path = entry.path.section(QChar(u'\0'), 0, 0);
            name = entry.path.toUtf8();
        }
        else
        {
            entry.path = NNameDecoder::Decode(name);
        }
        entry.data = Cut(file, pos, size);
        if((flags & (IS_MIXED | IS_MIXED_IN_BLOCKS)) != 0)
        {
            entry.data = Unmix(entry.data, name, (flags & IS_MIXED_IN_BLOCKS) != 0);
        }
        pos += size;
        files.push_back(std::move(entry));
    }
    return files;
}

// One item of a list in which names, paths, versions, and sizes are written as text
struct NTextItem
{
    QString path;
    NExtent data;
};

// Returns nothing if there is something else at this place.
std::optional<NTextItem> ReadTextItem(const NFileReader& file, const quint64 pos, const bool isWide)
{
    constexpr size_t MAX_TEXTS = 4096;
    constexpr int FIELDS = 4; // name, path, version, size
    const QByteArray bytes = file.Peek(pos, MAX_TEXTS);
    QStringList texts;
    qsizetype place = 0;
    while(texts.size() < FIELDS)
    {
        const QByteArrayView rest = QByteArrayView(bytes).sliced(place);
        QString text;
        qsizetype size = rest.indexOf('\0');
        if(isWide)
        {
            size = 0;
            while(size + 1 < rest.size() && (rest[size] != 0 || rest[size + 1] != 0))
            {
                text += QChar(qFromLittleEndian<quint16>(rest.data() + size));
                size += sizeof(char16_t);
            }
            size++; // The last zero takes two bytes.
        }
        else if(size >= 0)
        {
            text = NNameDecoder::Decode(rest.first(size).toByteArray());
        }
        if(size < 0 || size >= rest.size())
        {
            return std::nullopt;
        }
        texts.append(text);
        place += size + 1;
    }
    static const QRegularExpression VERSION(QStringLiteral("^[0-9][0-9., ]*$"));
    bool isNumber = false;
    NTextItem item;
    item.path = texts[1];
    item.data = { pos + static_cast<quint64>(place), texts.back().toULongLong(&isNumber) };
    const bool isRight = isNumber && !texts.front().isEmpty() && texts[1].endsWith(texts.front(), Qt::CaseInsensitive) && (texts[2].isEmpty() || VERSION.match(texts[2]).hasMatch()) && item.data.size <= file.GetSize() - item.data.offset;
    std::optional<NTextItem> result = isRight ? std::optional(item) : std::nullopt;
    return result;
}

std::vector<NSetupFile> ReadPlain(const NFileReaderPtr& file, quint64 pos, const bool isWide)
{
    quint32 count = MAX_FILES;
    if(isWide)
    {
        const QByteArray bytes = file->ReadBlock(pos, sizeof(count));
        count = std::min(count, qFromLittleEndian<quint32>(bytes.constData()));
        pos += sizeof(count);
    }
    std::vector<NSetupFile> files;
    std::optional<NTextItem> item = ReadTextItem(*file, pos, isWide);
    while(item && files.size() < count)
    {
        files.push_back({ .path = item->path, .data = Cut(file, item->data.offset, item->data.size) });
        item = ReadTextItem(*file, item->data.offset + item->data.size, isWide);
    }
    return files;
}

enum class NListKind
{
    NONE,
    MARKED,
    TEXT,
    WIDE_TEXT,
};

// Looks behind the program. pos: where the list starts
NListKind FindList(const NFileReader& file, quint64& pos)
{
    NListKind kind = NListKind::NONE;
    if(file.Peek(0, 2) == "MZ")
    {
        const NPeParser program(file);
        pos = program.GetEnd();
        const QByteArray mark = file.Peek(pos, MARK_SIZE);
        if(mark == FILE_MARK || mark == STREAM_MARK)
        {
            kind = NListKind::MARKED;
        }
        else if(ReadTextItem(file, pos, false))
        {
            kind = NListKind::TEXT;
        }
        else if(ReadTextItem(file, pos + sizeof(quint32), true))
        {
            kind = NListKind::WIDE_TEXT;
        }
    }
    return kind;
}

void AddSetup(NPackedReader& reader, const std::vector<NSetupFile>& files)
{
    // The cabinets of a set by their folder and name, such as "disk1/data"
    static const QRegularExpression PART(QStringLiteral("^(.*?)([0-9]+\\.(?:cab|hdr))$"));
    QHash<QString, NFileReaderPtr> parts;
    for(const NSetupFile& file : files)
    {
        const QString path = NGamePack::CleanPath(file.path).toLower();
        if(!file.isPacked && PART.match(path).hasMatch() && file.data->Peek(0, NShieldCabinet::MAGIC.size()) == NShieldCabinet::MAGIC)
        {
            parts.insert(path, file.data);
        }
    }
    QHash<QString, std::shared_ptr<NShieldCabinet>> cabinets;
    for(const QString& path : parts.keys())
    {
        const QString name = PART.match(path).captured(1);
        if(path == name + QStringLiteral("1.cab"))
        {
            try
            {
                cabinets.insert(name, std::make_shared<NShieldCabinet>([&parts, &name](const QString& ending)
                                                                       {
                                                                           return parts.value(name + ending);
                                                                       }));
            }
            catch(const NArchiveError&)
            {
                // The files of this set are shown as they are.
            }
        }
    }
    NUniquePaths paths;
    for(const NSetupFile& file : files)
    {
        const QString path = NGamePack::CleanPath(file.path);
        const QString key = path.toLower();
        const QString name = PART.match(key).captured(1);
        if(parts.contains(key) && cabinets.contains(name))
        {
            if(key == name + QStringLiteral("1.cab"))
            {
                cabinets.value(name)->AddFiles(reader, path.first(name.size()) + QLatin1Char('/'));
            }
            continue;
        }
        NArchiveEntry entry;
        entry.path = paths.Make(path);
        entry.size = file.isPacked ? NArchiveEntry::UNKNOWN_SIZE : static_cast<qint64>(file.data->GetSize());
        const auto open = [data = file.data, isPacked = file.isPacked]
        {
            NSourcePtr source = std::make_unique<NFileSource>(data, 0, data->GetSize());
            source = isPacked ? NGamePack::OpenZlib(std::move(source)) : std::move(source);
            return source;
        };
        reader.AddFile(std::move(entry), file.isPacked ? std::nullopt : std::optional<quint64>(file.data->GetSize()), std::nullopt, open);
    }
}

}

QStringList NShieldFormat::GetSuffixes() const
{
    return { QStringLiteral("cab"), QStringLiteral("hdr"), QStringLiteral("exe") };
}

bool NShieldFormat::IsMatch(const NFileReader& file) const
{
    bool isMatch = file.Peek(0, NShieldCabinet::MAGIC.size()) == NShieldCabinet::MAGIC;
    if(!isMatch)
    {
        quint64 pos = 0;
        isMatch = FindList(file, pos) != NListKind::NONE;
    }
    return isMatch;
}

NArchiveReaderPtr NShieldFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    if(file->Peek(0, NShieldCabinet::MAGIC.size()) != NShieldCabinet::MAGIC)
    {
        quint64 pos = 0;
        const NListKind kind = FindList(*file, pos);
        AddSetup(*reader, kind == NListKind::MARKED ? ReadMarked(file, pos) : ReadPlain(file, pos, kind == NListKind::WIDE_TEXT));
        return reader;
    }
    static const QRegularExpression NUMBER(QStringLiteral("[0-9]+\\.[^.]*$"));
    const QString own = QFileInfo(file->GetPath()).fileName();
    const QString name = QString(own).remove(NUMBER);
    const NShieldCabinet cabinet([&](const QString& ending)
                                 {
                                     NFileReaderPtr part;
                                     const QString path = NGamePack::GetNeighbor(*file, name + ending);
                                     if(own.isEmpty() || own.compare(name + ending, Qt::CaseInsensitive) == 0)
                                     {
                                         part = !own.isEmpty() || ending == QStringLiteral("1.cab") ? file : nullptr;
                                     }
                                     else if(QFileInfo(path).isFile())
                                     {
                                         part = std::make_shared<NFileReader>(path);
                                     }
                                     return part;
                                 },
                                 [folder = QFileInfo(file->GetPath()).path()](const QString& path)
                                 {
                                     const QString full = folder + QLatin1Char('/') + path;
                                     const NFileReaderPtr next = QFileInfo(full).isFile() ? std::make_shared<NFileReader>(full) : nullptr;
                                     return next;
                                 });
    cabinet.AddFiles(*reader);
    return reader;
}

}
