#include "NPythonFormat.h"

#include "NFileSource.h"
#include "NGamePack.h"
#include "NJoinedSource.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NProgramFile.h"
#include "NPythonValue.h"
#include "NUniquePaths.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 TAIL_SIZE = 88; // mark, size of all, place and size of the list, version, name of the library
constexpr quint64 MARK_SIZE = 8;
constexpr quint64 MAX_FILE = 2048ULL * 1024 * 1024;

const QByteArray& GetMark()
{
    static const QByteArray MARK = QByteArray::fromHex("4d45490c0b0a0b0e"); // MEI
    return MARK;
}

// The mark is at the end of the program. Only a signature can follow it.
std::optional<quint64> FindTail(const NFileReader& file)
{
    constexpr quint64 MAX_SEARCH = 1024 * 1024;
    std::optional<quint64> tail;
    if(NProgramFile::IsProgram(file) || file.Peek(0, 4) == "PYZ\0")
    {
        const quint64 start = file.GetSize() - std::min(file.GetSize(), MAX_SEARCH);
        const qsizetype found = file.Peek(start, MAX_SEARCH).lastIndexOf(GetMark());
        const quint64 position = start + static_cast<quint64>(std::max<qsizetype>(found, 0));
        tail = found >= 0 && file.GetSize() - position >= TAIL_SIZE ? std::optional(position) : tail;
    }
    return tail;
}

class NPythonReader final
{
public:
    explicit NPythonReader(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Open()
    {
        constexpr quint64 ITEM_HEAD = 18;
        constexpr char SCRIPT = 's';
        constexpr char MODULE = 'm';
        constexpr char PACKAGE = 'M';
        constexpr char LIBRARY = 'z';
        constexpr char OPTION = 'o';
        constexpr char DEPENDENCY = 'd';
        constexpr char LINK = 'n';
        struct NItem
        {
            NExtent data;
            quint64 size = 0;
            bool isPacked = false;
            char kind = 0;
            QString name;
        };
        const std::optional<quint64> tail = FindTail(*this->file);
        if(!tail)
        {
            ThrowDamaged();
        }
        NByteParser head(this->file->ReadBlock(*tail + MARK_SIZE, TAIL_SIZE - MARK_SIZE));
        const quint32 wholeSize = head.ReadBe32();
        const quint32 listPos = head.ReadBe32();
        const quint32 listSize = head.ReadBe32();
        this->version = head.ReadBe32();
        const quint64 end = *tail + TAIL_SIZE;
        if(wholeSize > end || listPos > wholeSize || listSize > wholeSize - listPos)
        {
            ThrowDamaged();
        }
        const quint64 start = end - wholeSize;
        NByteParser list(this->file->ReadBlock(start + listPos, listSize));
        std::vector<NItem> items;
        while(list.GetLeft() >= ITEM_HEAD)
        {
            const quint32 itemSize = list.ReadBe32();
            NItem item;
            item.data.offset = start + list.ReadBe32();
            item.data.size = list.ReadBe32();
            item.size = list.ReadBe32();
            item.isPacked = list.ReadU8() != 0;
            item.kind = static_cast<char>(list.ReadU8());
            if(itemSize < ITEM_HEAD || item.data.offset > end || item.data.size > end - item.data.offset)
            {
                ThrowDamaged();
            }
            item.name = NNameDecoder::Decode(NGamePack::ReadName(list, itemSize - ITEM_HEAD));
            items.push_back(item);
        }
        // The libraries tell the version that compiled scripts need in front of them.
        for(const NItem& item : items)
        {
            if(item.kind == LIBRARY)
            {
                AddLibrary(item.name, item.data, item.isPacked, item.size);
            }
        }
        for(const NItem& item : items)
        {
            if(item.kind == SCRIPT || item.kind == MODULE || item.kind == PACKAGE)
            {
                // Older versions keep the head of modules.
                const bool hasHead = item.kind != SCRIPT && Unpack(item.data, item.isPacked, item.size).startsWith(this->codeHead.left(sizeof(quint32)));
                Add(item.name + QStringLiteral(".pyc"), item.data, item.isPacked, item.size, hasHead ? QByteArray() : this->codeHead);
            }
            else if(item.kind == LINK)
            {
                NArchiveEntry entry;
                entry.path = this->paths.Make(NGamePack::CleanPath(item.name));
                entry.linkTarget = NNameDecoder::Decode(Unpack(item.data, item.isPacked, item.size)).remove(QChar::Null);
                this->reader->AddEntry(std::move(entry));
            }
            else if(item.kind != LIBRARY && item.kind != OPTION && item.kind != DEPENDENCY)
            {
                Add(item.name, item.data, item.isPacked, item.size, QByteArray());
            }
        }
        return std::move(this->reader);
    }

private:
    [[nodiscard]] static NSourcePtr OpenData(const NFileReaderPtr& file, const NExtent& data, bool isPacked)
    {
        NSourcePtr source = std::make_unique<NFileSource>(file, data.offset, data.size);
        source = isPacked ? NGamePack::OpenZlib(std::move(source)) : std::move(source);
        return source;
    }

    [[nodiscard]] QByteArray Unpack(const NExtent& data, bool isPacked, quint64 size) const
    {
        const NSourcePtr source = OpenData(this->file, data, isPacked);
        const QByteArray result = NGamePack::ReadAll(*source, std::min(size, MAX_FILE));
        return result;
    }

    // start: what comes in front of the data
    void Add(const QString& name, const NExtent& data, bool isPacked, std::optional<quint64> size, const QByteArray& start)
    {
        NArchiveEntry entry;
        entry.path = this->paths.Make(NGamePack::CleanPath(name));
        const std::optional<quint64> fullSize = size ? std::optional(*size + static_cast<quint64>(start.size())) : std::nullopt;
        entry.size = fullSize ? static_cast<qint64>(*fullSize) : NArchiveEntry::UNKNOWN_SIZE;
        if(start.isEmpty())
        {
            this->reader->AddFile(std::move(entry), fullSize, std::nullopt, [file = this->file, data, isPacked]
                                  {
                                      NSourcePtr source = OpenData(file, data, isPacked);
                                      return source;
                                  });
        }
        else
        {
            this->reader->AddFile(std::move(entry), fullSize, std::nullopt, [file = this->file, data, isPacked, start]
                                  {
                                      const NSourcePtr source = OpenData(file, data, isPacked);
                                      NSourcePtr joined = std::make_unique<NMemorySource>(start + NGamePack::ReadAll(*source, MAX_FILE));
                                      return joined;
                                  });
        }
    }

    // A library with many modules (PYZ). Its list is a value of Python.
    void AddLibrary(const QString& name, const NExtent& data, bool isPacked, quint64 size)
    {
        constexpr quint64 HEAD_SIZE = 12;
        constexpr quint32 FIRST_LONG_VERSION = 307; // with three more numbers in front of the code
        constexpr quint32 FIRST_MIDDLE_VERSION = 303;
        constexpr quint32 TWO_DIGITS = 100; // 27 and 39 stand for 2.7 and 3.9
        constexpr int SHORT_HEAD = 4;
        constexpr int MIDDLE_HEAD = 8;
        constexpr int LONG_HEAD = 12;
        constexpr size_t ITEM_VALUES = 3;
        NFileReaderPtr library = this->file;
        quint64 start = data.offset;
        if(isPacked)
        {
            const QByteArray bytes = Unpack(data, isPacked, size);
            library = std::make_shared<NFileReader>(this->file, static_cast<quint64>(bytes.size()), [bytes](quint64 offset, quint8* out, size_t wanted)
                                                    {
                                                        const QByteArrayView part = QByteArrayView(bytes).sliced(static_cast<qsizetype>(offset)).first(std::min<qsizetype>(static_cast<qsizetype>(wanted), bytes.size() - static_cast<qsizetype>(offset)));
                                                        std::ranges::copy(part, out);
                                                        return static_cast<size_t>(part.size());
                                                    });
            start = 0;
        }
        const quint64 end = isPacked ? library->GetSize() : data.offset + data.size;
        NByteParser head(library->ReadBlock(start, HEAD_SIZE));
        if(head.ReadBytes(sizeof(quint32)) != QByteArrayView("PYZ\0", 4))
        {
            Add(name, data, isPacked, size, QByteArray());
            return;
        }
        const QByteArray code = head.ReadBytes(sizeof(quint32));
        const quint32 whole = this->version < TWO_DIGITS ? this->version / 10 * 100 + this->version % 10 : this->version;
        this->codeHead = code + QByteArray(whole >= FIRST_LONG_VERSION ? LONG_HEAD : whole >= FIRST_MIDDLE_VERSION ? MIDDLE_HEAD
                                                                                                                   : SHORT_HEAD,
                                           '\0');
        const quint64 listPos = start + head.ReadBe32();
        if(listPos > end)
        {
            ThrowDamaged();
        }
        const NPythonValue list = NPythonValue::Read(library->ReadBlock(listPos, end - listPos));
        const auto addModule = [&](const NPythonValue& title, const NPythonValue& place)
        {
            enum NKind : qint64
            {
                MODULE = 0,
                PACKAGE = 1,
                DATA = 2,
                NAMESPACE = 3
            };
            if(place.items.size() < ITEM_VALUES)
            {
                ThrowDamaged();
            }
            const qint64 kind = place.items[0].number;
            const quint64 offset = start + static_cast<quint64>(place.items[1].number);
            const quint64 packedSize = static_cast<quint64>(place.items[2].number);
            if(offset > end || packedSize > end - offset)
            {
                ThrowDamaged();
            }
            if(kind == NAMESPACE || packedSize == 0)
            {
                return; // a folder without code
            }
            const QString path = title.text.contains(QLatin1Char('/')) ? title.text : QString(title.text).replace(QLatin1Char('.'), QLatin1Char('/'));
            const QString full = QStringLiteral("modules/") + path + (kind == PACKAGE ? QStringLiteral("/__init__.pyc") : kind == DATA ? QString()
                                                                                                                                       : QStringLiteral(".pyc"));
            const NFileReaderPtr mainFile = std::exchange(this->file, library);
            Add(full, { offset, packedSize }, true, std::nullopt, kind == DATA ? QByteArray() : this->codeHead);
            this->file = mainFile;
        };
        // A list of (name, place), or a dictionary in older versions
        const bool isList = !list.items.empty() && !list.items.front().items.empty();
        for(size_t index = 0; index < list.items.size(); index += isList ? 1 : 2)
        {
            if(isList ? list.items[index].items.size() < 2 : index + 1 >= list.items.size())
            {
                ThrowDamaged();
            }
            addModule(isList ? list.items[index].items[0] : list.items[index], isList ? list.items[index].items[1] : list.items[index + 1]);
        }
    }

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NUniquePaths paths;
    QByteArray codeHead;
    quint32 version = 0;
};

}

QStringList NPythonFormat::GetSuffixes() const
{
    return { QStringLiteral("exe") };
}

bool NPythonFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindTail(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NPythonFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NPythonReader(file).Open();
    return reader;
}

}
