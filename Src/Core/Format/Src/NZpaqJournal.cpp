#include "NZpaqJournal.h"

#include <QCryptographicHash>
#include <QRegularExpression>
#include <QTimeZone>

#include "NBlockSource.h"
#include "NByteParser.h"
#include "NFileSource.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_INDEX_SIZE = 512ULL * 1024 * 1024;
constexpr quint64 MAX_BLOCK_SIZE = 1024ULL * 1024 * 1024;

// Unpacks the rest of a segment, but not more than maxSize bytes.
std::vector<quint8> ReadSegment(NZpaqBlock& block, quint64 maxSize)
{
    constexpr size_t STEP = 1024 * 1024;
    std::vector<quint8> data;
    size_t count = 1;
    size_t size = 0;
    while(count > 0 && size < maxSize)
    {
        data.resize(static_cast<size_t>(std::min<quint64>(maxSize, std::max(data.size(), size + STEP))));
        count = block.Read(data.data() + size, data.size() - size);
        size += count;
    }
    data.resize(size);
    return data;
}

QString GetPath(QByteArray name)
{
    // Backups often have full paths. Keep them below the target folder.
    static const QRegularExpression root(QStringLiteral("^([A-Za-z]:)?/+"));
    QString path = NNameDecoder::Decode(name.replace('\\', '/'));
    path.remove(root);
    return path;
}

}

bool NZpaqJournal::IsMatch(const NZpaqBlock::NSegment& segment)
{
    const bool isMatch = segment.comment.endsWith("jDC\x01");
    return isMatch;
}

NZpaqJournal::NZpaqJournal(NFileReaderPtr file)
    : file(std::move(file))
{
}

NArchiveReaderPtr NZpaqJournal::Open(const NFileReaderPtr& file)
{
    const auto journal = std::make_shared<NZpaqJournal>(file);
    journal->ReadBlocks();
    auto reader = std::make_unique<NPackedReader>();
    journal->AddFiles(*reader, journal);
    if(journal->listError)
    {
        reader->SetListError(*journal->listError);
    }
    return reader;
}

void NZpaqJournal::ReadBlocks()
{
    std::optional<quint64> position = 0;
    while(position && *position < this->file->GetSize())
    {
        try
        {
            position = ReadBlock(*position);
        }
        catch(const NArchiveError& error)
        {
            if(this->files.empty() || error.GetKind() == NArchiveErrorKind::CANCELED)
            {
                throw;
            }
            this->listError = error;
            position.reset();
        }
    }
}

std::optional<quint64> NZpaqJournal::ReadBlock(quint64 position)
{
    // The name is "jDC", the date, the kind of the block, and the number of its first fragment.
    constexpr qsizetype NAME_SIZE = 28;
    constexpr qsizetype KIND_POS = 17;
    constexpr quint64 HEADER_SIZE = 8;
    const NInputPtr input = MakeInput(std::make_unique<NFileSource>(this->file, position, this->file->GetSize() - position));
    NZpaqBlock block(input);
    const std::optional<NZpaqBlock::NSegment> segment = block.Next();
    if(!segment || !IsMatch(*segment) || segment->name.size() != NAME_SIZE)
    {
        ThrowDamaged();
    }
    bool isNumber = false;
    const quint32 number = segment->name.sliced(KIND_POS + 1).toUInt(&isNumber);
    if(!isNumber)
    {
        ThrowDamaged();
    }
    const char kind = segment->name.at(KIND_POS);
    QByteArray data;
    if(kind == 'd')
    {
        block.Skip();
    }
    else
    {
        const std::vector<quint8> unpacked = ReadSegment(block, MAX_INDEX_SIZE);
        if(unpacked.size() == MAX_INDEX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        data = QByteArray(reinterpret_cast<const char*>(unpacked.data()), static_cast<qsizetype>(unpacked.size()));
    }
    if(block.Next())
    {
        ThrowDamaged();
    }

    std::optional<quint64> next = position + input->GetOffset();
    switch(kind)
    {
    case 'c': // the start of an update, with the size of its data
    {
        NByteParser parser(data);
        const quint64 size = parser.ReadLe64();
        this->dataPos = *next;
        if(data.size() < static_cast<qsizetype>(HEADER_SIZE) || (size >> 63) != 0)
        {
            next.reset(); // The update was never finished.
        }
        else if(size > this->file->GetSize() - *next)
        {
            ThrowDamaged();
        }
        else
        {
            *next += size;
        }
        break;
    }
    case 'd':
        break;
    case 'h':
        ReadFragments(data, number);
        break;
    case 'i':
        ReadFiles(data);
        break;
    default:
        ThrowDamaged();
    }
    return next;
}

void NZpaqJournal::ReadFragments(const QByteArray& table, quint32 number)
{
    constexpr quint64 ITEM_SIZE = 24;
    NByteParser parser(table);
    NBlock block;
    block.offset = this->dataPos;
    block.packedSize = parser.ReadLe32();
    block.firstFragment = number;
    block.fragmentCount = static_cast<quint32>(parser.GetLeft() / ITEM_SIZE);
    if(parser.GetLeft() % ITEM_SIZE != 0 || number == 0 || number > this->fragments.size())
    {
        ThrowDamaged();
    }
    this->fragments.resize(std::max<size_t>(this->fragments.size(), size_t{ number } + block.fragmentCount));
    quint64 size = 0;
    for(quint32 index = 0; index < block.fragmentCount; index++)
    {
        NFragment& fragment = this->fragments[size_t{ number } + index];
        std::ranges::copy(parser.ReadBytes(fragment.sha1.size()), fragment.sha1.begin());
        fragment.block = static_cast<quint32>(this->blocks.size());
        fragment.offset = static_cast<quint32>(size);
        fragment.size = parser.ReadLe32();
        size += fragment.size;
        if(size > MAX_BLOCK_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
    }
    block.size = static_cast<quint32>(size);
    this->blocks.push_back(block);
    this->dataPos += block.packedSize;
}

void NZpaqJournal::ReadFiles(const QByteArray& table)
{
    constexpr quint32 EXECUTE_BITS = 0111;
    NByteParser parser(table);
    while(parser.GetLeft() > 0)
    {
        const quint64 date = parser.ReadLe64(); // as a number like 20261231235959
        const QByteArray name = parser.ReadCString();
        if(date == 0)
        {
            this->files.erase(name);
            continue;
        }
        NFile item;
        item.modified = QDateTime::fromString(QString::number(date), QStringLiteral("yyyyMMddHHmmss"));
        item.modified.setTimeZone(QTimeZone::UTC);
        const QByteArray attributes = parser.ReadBytes(parser.ReadLe32());
        if(attributes.size() >= 3 && attributes.at(0) == 'u')
        {
            const quint32 mode = static_cast<quint8>(attributes.at(1)) | static_cast<quint32>(static_cast<quint8>(attributes.at(2))) << 8;
            item.isExecutable = (mode & EXECUTE_BITS) != 0;
        }
        const quint32 count = parser.ReadLe32();
        if(count > parser.GetLeft() / sizeof(quint32))
        {
            ThrowDamaged();
        }
        item.fragments.resize(count);
        for(quint32& fragment : item.fragments)
        {
            fragment = parser.ReadLe32();
            if(fragment == 0 || fragment >= this->fragments.size())
            {
                ThrowDamaged();
            }
            item.size += this->fragments[fragment].size;
        }
        this->files.insert_or_assign(name, std::move(item));
    }
}

quint64 NZpaqJournal::GetMemory() const
{
    quint64 memory = 0;
    for(const NBlock& block : this->blocks)
    {
        try
        {
            const NZpaqBlock header(MakeInput(std::make_unique<NFileSource>(this->file, block.offset, block.packedSize)));
            memory = std::max(memory, header.GetMemory() + 2 * quint64{ block.size });
        }
        catch(const NArchiveError&)
        {
            // Extracting reports it.
        }
    }
    return memory;
}

void NZpaqJournal::AddFiles(NPackedReader& reader, const std::shared_ptr<NZpaqJournal>& self)
{
    std::vector<std::pair<const QByteArray, NFile>*> stored;
    for(auto& item : this->files)
    {
        if(item.second.size > 0)
        {
            stored.push_back(&item);
            continue;
        }
        NArchiveEntry entry;
        entry.path = GetPath(item.first);
        entry.modified = item.second.modified;
        entry.isDirectory = entry.path.endsWith(QLatin1Char('/'));
        entry.isExecutable = item.second.isExecutable;
        if(entry.isDirectory)
        {
            entry.path.chop(1);
        }
        if(!entry.path.isEmpty())
        {
            reader.AddEntry(std::move(entry));
        }
    }

    // The files that start in the same block form a stream, so that different threads unpack different blocks.
    std::ranges::stable_sort(stored, {}, [](const auto* item)
                             {
                                 return item->second.fragments.front();
                             });
    const quint64 memory = GetMemory();
    std::shared_ptr<std::vector<NRun>> runs;
    std::optional<quint32> streamBlock;
    quint64 offset = 0;
    for(auto* const item : stored)
    {
        NFile& source = item->second;
        const quint32 firstBlock = this->fragments[source.fragments.front()].block;
        if(streamBlock != firstBlock)
        {
            streamBlock = firstBlock;
            offset = 0;
            runs = std::make_shared<std::vector<NRun>>();
            reader.AddStream([self, runs]
                             {
                                 quint32 maxSize = 0;
                                 for(const NRun& run : *runs)
                                 {
                                     maxSize = std::max(maxSize, self->blocks[run.block].size);
                                 }
                                 NSourcePtr data = std::make_unique<NBlockSource>(runs->size(), maxSize, [self, runs](quint64 index)
                                                                                  {
                                                                                      const NRun& run = (*runs)[static_cast<size_t>(index)];
                                                                                      const std::shared_ptr<const NData> block = self->GetData(run.block);
                                                                                      const auto start = block->begin() + run.offset;
                                                                                      return NBlockSource::NBlock(start, start + run.size);
                                                                                  });
                                 return data;
                             },
                             memory);
        }
        for(const quint32 number : source.fragments)
        {
            const NFragment& fragment = this->fragments[number];
            const bool isNext = !runs->empty() && runs->back().block == fragment.block && runs->back().offset + runs->back().size == fragment.offset;
            if(isNext)
            {
                runs->back().size += fragment.size;
            }
            else if(fragment.size > 0)
            {
                runs->push_back({ fragment.block, fragment.offset, fragment.size });
            }
        }
        NArchiveEntry entry;
        entry.path = GetPath(item->first);
        entry.modified = source.modified;
        entry.isExecutable = source.isExecutable;
        entry.size = static_cast<qint64>(source.size);
        reader.AddFile(std::move(entry), NPackedFile{ offset, source.size, std::nullopt, {}, {} });
        offset += source.size;
    }
    this->files.clear();
}

std::shared_ptr<const NZpaqJournal::NData> NZpaqJournal::GetData(quint32 index)
{
    constexpr quint64 MAX_KEPT_SIZE = 512ULL * 1024 * 1024;
    std::shared_ptr<NKept> item;
    {
        const std::scoped_lock lock(this->keptMutex);
        const auto found = std::ranges::find(this->kept, index, [](const std::shared_ptr<NKept>& candidate)
                                             {
                                                 return candidate->block;
                                             });
        if(found != this->kept.end())
        {
            item = *found;
            this->kept.erase(found);
        }
        else
        {
            item = std::make_shared<NKept>();
            item->block = index;
        }
        this->kept.push_front(item);
    }
    // Other threads that need this block wait here.
    const std::scoped_lock itemLock(item->mutex);
    if(!item->data)
    {
        item->data = Unpack(this->blocks[index]);
        const std::scoped_lock lock(this->keptMutex);
        if(std::ranges::find(this->kept, item) != this->kept.end())
        {
            item->size = item->data->size();
            this->keptSize += item->size;
        }
        while(this->keptSize > MAX_KEPT_SIZE && this->kept.size() > 1)
        {
            this->keptSize -= this->kept.back()->size;
            this->kept.pop_back();
        }
    }
    return item->data;
}

std::shared_ptr<const NZpaqJournal::NData> NZpaqJournal::Unpack(const NBlock& block) const
{
    NZpaqBlock source(MakeInput(std::make_unique<NFileSource>(this->file, block.offset, block.packedSize)));
    const std::optional<NZpaqBlock::NSegment> segment = source.Next();
    if(!segment)
    {
        ThrowDamaged();
    }
    // A list of the fragments follows the data. The index has the same list.
    const auto data = std::make_shared<const NData>(ReadSegment(source, block.size));
    if(data->size() < block.size)
    {
        ThrowDamaged();
    }
    for(quint32 index = 0; index < block.fragmentCount; index++)
    {
        const NFragment& fragment = this->fragments[size_t{ block.firstFragment } + index];
        const QByteArrayView view(data->data() + fragment.offset, static_cast<qsizetype>(fragment.size));
        if(QCryptographicHash::hash(view, QCryptographicHash::Sha1) != QByteArrayView(fragment.sha1.data(), fragment.sha1.size()))
        {
            throw NArchiveError(NArchiveErrorKind::CHECKSUM);
        }
    }
    return data;
}

}
