#include "NRarFormat.h"

#include <QRegularExpression>

#include "NPackedReader.h"
#include "NProgramFile.h"
#include "NRar4Parser.h"
#include "NRar5Parser.h"
#include "NRarSource.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_VOLUMES = 100000;

const QByteArray SIGNATURE_4 = QByteArrayLiteral("Rar!\x1A\x07\x00");
const QByteArray SIGNATURE_5 = QByteArrayLiteral("Rar!\x1A\x07\x01\x00");

// Returns the size of the signature, 0 if there is none.
quint64 GetSignatureSize(const NFileReader& file, quint64 offset)
{
    const QByteArray head = file.Peek(offset, static_cast<size_t>(SIGNATURE_5.size()));
    quint64 size = 0;
    if(head.startsWith(SIGNATURE_5))
    {
        size = static_cast<quint64>(SIGNATURE_5.size());
    }
    else if(head.startsWith(SIGNATURE_4))
    {
        size = static_cast<quint64>(SIGNATURE_4.size());
    }
    return size;
}

// Programs that can open RAR files have the signature in them too, so what comes after it has to fit.
bool HasFirstHeader(const NFileReader& file, const quint64 offset)
{
    constexpr quint64 MAX_HEADER = 16;
    constexpr quint8 OLD_MAIN = 0x73;
    constexpr quint8 MAIN = 1;
    constexpr quint8 CIPHER = 4;
    constexpr qsizetype SUM_SIZE_5 = 4;
    constexpr quint8 HAS_MORE = 0x80;
    const quint64 size = GetSignatureSize(file, offset);
    const QByteArray head = file.Peek(offset + size, MAX_HEADER);
    if(size == 0 || head.size() < static_cast<qsizetype>(MAX_HEADER))
    {
        return false;
    }
    if(size != static_cast<quint64>(SIGNATURE_5.size()))
    {
        return static_cast<quint8>(head[2]) == OLD_MAIN;
    }
    qsizetype pos = SUM_SIZE_5;
    while(pos + 2 < head.size() && (static_cast<quint8>(head[pos]) & HAS_MORE) != 0)
    {
        pos++;
    }
    const auto kind = static_cast<quint8>(head[pos + 1]);
    return kind == MAIN || kind == CIPHER;
}

std::optional<quint64> FindStart(const NFileReader& file, quint64 offset)
{
    std::optional<quint64> start;
    if(GetSignatureSize(file, offset) != 0)
    {
        start = offset;
    }
    else if(offset == 0)
    {
        start = NProgramFile::FindArchive(file, SIGNATURE_4.first(6), [&file](quint64 position)
                                          {
                                              const bool isArchive = HasFirstHeader(file, position);
                                              return isArchive;
                                          });
    }
    return start;
}

NRarVolume ReadVolume(const NFileReader& file, quint64 offset, NKeyMaker& keys)
{
    const std::optional<quint64> start = FindStart(file, offset);
    if(!start)
    {
        ThrowDamaged();
    }
    const quint64 signatureSize = GetSignatureSize(file, *start);
    NRarVolume volume;
    if(signatureSize == static_cast<quint64>(SIGNATURE_5.size()))
    {
        volume = NRar5Parser(file, *start + signatureSize, keys).Parse();
    }
    else
    {
        volume = NRar4Parser(file, *start + signatureSize, keys).Parse();
    }
    return volume;
}

// The names of the volumes: name.part1.rar, name.part2.rar ... or name.rar, name.r00, name.r01 ...
class NVolumeNames final
{
public:
    NVolumeNames(const QString& path, bool hasNewNames)
    {
        static const QRegularExpression PART(QStringLiteral("^(.*?)(\\d+)(\\.[^./]*)$"), QRegularExpression::DotMatchesEverythingOption);
        this->match = PART.match(path);
        this->isNumbered = hasNewNames && this->match.hasMatch();
        this->base = path.first(path.lastIndexOf(QLatin1Char('.')) + 1);
    }

    // Counts from 0. Returns an empty string if there is no such file.
    [[nodiscard]] QString Find(int number) const
    {
        QString path;
        if(this->isNumbered)
        {
            path = this->match.captured(1) + QStringLiteral("%1").arg(number + 1, static_cast<int>(this->match.capturedLength(2)), 10, QLatin1Char('0'));
            path = QFile::exists(path + QStringLiteral(".rar")) ? path + QStringLiteral(".rar") : path + this->match.captured(3);
        }
        else if(number == 0)
        {
            path = this->base + QStringLiteral("rar");
            path = QFile::exists(path) ? path : this->base + QStringLiteral("exe");
        }
        else
        {
            const char letter = static_cast<char>('r' + (number - 1) / 100);
            path = this->base + QLatin1Char(letter) + QStringLiteral("%1").arg((number - 1) % 100, 2, 10, QLatin1Char('0'));
        }
        return path;
    }

private:
    QRegularExpressionMatch match;
    bool isNumbered = false;
    QString base;
};

// Reads all volumes. The items of a file that is split come out as one item.
class NVolumeReader final
{
public:
    explicit NVolumeReader(NFileReader& file)
        : file(file)
    {
    }

    void ReadAll()
    {
        static const QRegularExpression OLD_PART(QStringLiteral("\\.[r-z]\\d\\d$"), QRegularExpression::CaseInsensitiveOption);
        NRarVolume volume = ReadVolume(this->file, 0, *this->keys);
        this->isSolid = volume.isSolid;
        if(!volume.isVolume)
        {
            AddItems(volume);
            return;
        }

        const NVolumeNames names(this->file.GetPath(), volume.hasNewNames);
        const bool isLater = !volume.isFirst || (!volume.items.empty() && volume.items.front().isSplitBefore) || OLD_PART.match(this->file.GetPath()).hasMatch();
        if(isLater)
        {
            const QString first = names.Find(0);
            CheckExists(first);
            this->file.Clear();
            this->file.AddPart(first);
            volume = ReadVolume(this->file, 0, *this->keys);
            this->isSolid = volume.isSolid;
        }
        AddItems(volume);
        for(int number = 1; !volume.isLast && !this->error; number++)
        {
            const QString next = names.Find(number);
            if(number > MAX_VOLUMES || !QFile::exists(next))
            {
                this->error = NArchiveError(NArchiveErrorKind::MISSING_VOLUME, GetName(next));
                break;
            }
            const quint64 offset = this->file.GetSize();
            this->file.AddPart(next);
            volume = ReadVolume(this->file, offset, *this->keys);
            AddItems(volume);
        }
    }

    std::vector<NRarItem> items;
    std::optional<NArchiveError> error;
    bool isSolid = false;
    NKeyMakerPtr keys = std::make_shared<NKeyMaker>();

private:
    [[nodiscard]] static QString GetName(const QString& path)
    {
        QString name = path.section(QLatin1Char('/'), -1);
        return name;
    }

    static void CheckExists(const QString& path)
    {
        if(!QFile::exists(path))
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, GetName(path));
        }
    }

    void AddItems(NRarVolume& volume)
    {
        for(NRarItem& item : volume.items)
        {
            if(item.isSplitBefore && !this->items.empty() && this->items.back().isSplitAfter)
            {
                // The checksum in the last part is the one of the whole file.
                NRarItem& whole = this->items.back();
                whole.extents.insert(whole.extents.end(), item.extents.begin(), item.extents.end());
                whole.isSplitAfter = item.isSplitAfter;
                whole.crc = item.crc;
                whole.hash = item.hash;
            }
            else
            {
                this->items.push_back(std::move(item));
            }
        }
        this->error = volume.error;
    }

    NFileReader& file;
};

void AddItems(NPackedReader& reader, const NFileReaderPtr& file, const NVolumeReader& volumes)
{
    const quint64 memory = NRarSource::GetMemory(volumes.items);
    std::shared_ptr<std::vector<NRarItem>> group; // files that share their state
    quint64 position = 0;
    for(const NRarItem& item : volumes.items)
    {
        if(item.entry.isDirectory || !item.entry.linkTarget.isEmpty())
        {
            reader.AddEntry(item.entry);
            continue;
        }
        // The state does not pass through stored files, so what they say about it does not count.
        const bool isNewGroup = !group || !volumes.isSolid || (!item.isSolid && !item.isStored) || !item.size;
        if(isNewGroup)
        {
            group = std::make_shared<std::vector<NRarItem>>();
            position = 0;
            reader.AddStream([file, keys = volumes.keys, group]
                             {
                                 NSourcePtr source = std::make_unique<NRarSource>(file, keys, *group);
                                 return source;
                             },
                             memory);
        }
        group->push_back(item);
        // NRarSource checks the checksums that need a key.
        const bool hasMac = item.encryption && item.encryption->hasMac;
        reader.AddFile(item.entry, NPackedFile{ position, item.size, hasMac ? std::nullopt : item.crc, {}, {} });
        position += item.size.value_or(0);
    }
}

}

QStringList NRarFormat::GetSuffixes() const
{
    return { QStringLiteral("rar"), QStringLiteral("cbr") };
}

bool NRarFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindStart(file, 0).has_value();
    return isMatch;
}

NArchiveReaderPtr NRarFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    NVolumeReader volumes(*file);
    volumes.ReadAll();
    if(volumes.error)
    {
        if(volumes.items.empty())
        {
            throw *volumes.error;
        }
        reader->SetListError(*volumes.error);
    }
    AddItems(*reader, file, volumes);
    return reader;
}

}
