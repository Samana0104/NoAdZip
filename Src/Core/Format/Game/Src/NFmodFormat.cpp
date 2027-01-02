#include "NFmodFormat.h"

#include "NFmodSounds.h"
#include "NGamePack.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PART_HEAD_SIZE = 8;
constexpr quint64 FIRST_PART = 12;

[[nodiscard]] bool IsBank(const NFileReader& file)
{
    const QByteArray start = file.Peek(0, FIRST_PART);
    return start.startsWith("RIFF") && start.endsWith("FEV ");
}

[[nodiscard]] bool IsList(const NFileReader& file, quint64 offset)
{
    return file.Peek(offset, static_cast<size_t>(NFmodSounds::MARK.size())) == NFmodSounds::MARK;
}

[[nodiscard]] constexpr quint8 Reverse(quint8 value)
{
    value = static_cast<quint8>((value & 0x55) << 1 | (value >> 1 & 0x55));
    value = static_cast<quint8>((value & 0x33) << 2 | (value >> 2 & 0x33));
    return static_cast<quint8>(value << 4 | value >> 4);
}

// Shows encrypted sounds in their plain form. The bits of each byte are the other way round, and a byte of the password is mixed in, before
// or after that.
[[nodiscard]] NFileReaderPtr Decrypt(const NFileReaderPtr& file, const NExtent& data)
{
    const QByteArray key = file->GetPassword().toUtf8();
    for(const bool isMixedFirst : { true, false })
    {
        const auto read = [container = file, data, key, isMixedFirst](quint64 offset, quint8* out, size_t size)
        {
            const size_t count = container->ReadAt(data.offset + offset, out, static_cast<size_t>(std::min<quint64>(size, data.size - std::min(offset, data.size))));
            for(size_t index = 0; index < count; index++)
            {
                const quint8 letter = static_cast<quint8>(key[static_cast<qsizetype>((offset + index) % static_cast<quint64>(key.size()))]);
                out[index] = isMixedFirst ? Reverse(out[index] ^ letter) : Reverse(out[index]) ^ letter;
            }
            return count;
        };
        const auto view = std::make_shared<NFileReader>(file, data.size, read);
        if(IsList(*view, 0))
        {
            return view;
        }
    }
    throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
}

// Adds a list, which can be encrypted
void AddList(NPackedReader& reader, const NFileReaderPtr& file, const NExtent& data, const QString& folder)
{
    const bool isPlain = IsList(*file, data.offset);
    const NFileReaderPtr plain = isPlain ? file : Decrypt(file, data);
    NFmodSounds::Add(reader, std::make_shared<const NFmodSounds>(plain, isPlain ? data.offset : 0), folder);
}

[[nodiscard]] NArchiveReaderPtr OpenBank(const NFileReaderPtr& file)
{
    constexpr quint64 ALIGNMENT = 32;
    auto reader = std::make_unique<NPackedReader>();
    std::vector<NExtent> lists;
    std::vector<std::pair<QByteArray, NExtent>> others;
    for(quint64 pos = FIRST_PART; pos + PART_HEAD_SIZE <= file->GetSize();)
    {
        NByteParser head(file->ReadBlock(pos, PART_HEAD_SIZE));
        const QByteArray name = head.ReadBytes(4);
        const quint64 size = head.ReadLe32();
        pos += PART_HEAD_SIZE;
        if(size > file->GetSize() - pos)
        {
            ThrowDamaged();
        }
        if(name == "SND ")
        {
            const quint64 start = (pos + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
            if(start < pos + size)
            {
                lists.push_back({ start, pos + size - start });
            }
        }
        else
        {
            others.emplace_back(name, NExtent{ pos, size });
        }
        pos += size + size % 2;
    }
    for(size_t index = 0; index < lists.size(); index++)
    {
        AddList(*reader, file, lists[index], lists.size() > 1 ? QStringLiteral("%1/").arg(index + 1) : QString());
    }
    // What the game does with the sounds. Some banks only have this.
    for(const auto& [name, data] : others)
    {
        NGamePack::AddStored(*reader, file, QStringLiteral("Parts/") + NProgramFile::CleanName(QString::fromLatin1(name).trimmed()) + QStringLiteral(".bin"), data);
    }
    return reader;
}

// Unity puts the sounds of a game behind each other.
[[nodiscard]] NArchiveReaderPtr OpenLists(const NFileReaderPtr& file)
{
    constexpr size_t MAX_GAP = 4096;
    auto reader = std::make_unique<NPackedReader>();
    std::vector<std::shared_ptr<const NFmodSounds>> lists;
    quint64 pos = 0;
    for(bool isAtList = true; isAtList;)
    {
        lists.push_back(std::make_shared<const NFmodSounds>(file, pos));
        pos = lists.back()->GetEnd();
        const qsizetype next = file->Peek(pos, MAX_GAP).indexOf(QByteArrayView(NFmodSounds::MARK));
        isAtList = next >= 0;
        pos += static_cast<quint64>(std::max<qsizetype>(next, 0));
    }
    for(size_t index = 0; index < lists.size(); index++)
    {
        NFmodSounds::Add(*reader, lists[index], lists.size() > 1 ? QStringLiteral("%1/").arg(index + 1, 4, 10, QLatin1Char('0')) : QString());
    }
    if(pos + MAX_GAP < file->GetSize())
    {
        NGamePack::AddStored(*reader, file, QStringLiteral("rest.bin"), { pos, file->GetSize() - pos });
    }
    return reader;
}

}

QStringList NFmodFormat::GetSuffixes() const
{
    return { QStringLiteral("fsb"), QStringLiteral("bank"), QStringLiteral("resource") };
}

bool NFmodFormat::IsMatch(const NFileReader& file) const
{
    // An encrypted list has no mark that can be known.
    const bool isMatch = IsList(file, 0) || IsBank(file) || file.GetPath().endsWith(QLatin1StringView(".fsb"), Qt::CaseInsensitive);
    return isMatch;
}

NArchiveReaderPtr NFmodFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader;
    const QByteArray start = file->Peek(0, static_cast<size_t>(NFmodSounds::MARK.size()));
    if(IsBank(*file))
    {
        reader = OpenBank(file);
    }
    else if(IsList(*file, 0))
    {
        reader = OpenLists(file);
    }
    else if(start.startsWith("FSB"))
    {
        ThrowUnsupported(QString::fromLatin1(start)); // the lists of older versions
    }
    else
    {
        auto lists = std::make_unique<NPackedReader>();
        AddList(*lists, file, { 0, file->GetSize() }, {});
        reader = std::move(lists);
    }
    return reader;
}

}
