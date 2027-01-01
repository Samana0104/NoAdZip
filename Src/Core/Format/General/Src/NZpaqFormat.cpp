#include "NZpaqFormat.h"

#include "NFileSource.h"
#include "NNameDecoder.h"
#include "NZpaqCipher.h"
#include "NZpaqJournal.h"
#include <QFileInfo>

namespace NoAdZip
{

namespace
{

// A ZPAQ archive that is a plain list of files. A block can hold several files, and a file can go on in the next block.
class NZpaqReader final : public NArchiveReader
{
public:
    explicit NZpaqReader(NFileReaderPtr file);

    [[nodiscard]] size_t GetGroupCount() const override;
    [[nodiscard]] quint64 GetGroupMemory() const override;
    [[nodiscard]] std::optional<NArchiveError> GetListError() const override;
    void ReadGroup(size_t group, NEntrySink& sink) const override;

private:
    // Blocks that have to be read one after another
    struct NGroup
    {
        quint64 offset = 0;
        quint64 size = 0;
        qsizetype firstEntry = 0;
        qsizetype entryCount = 0;
    };

    // Returns the size of the block.
    [[nodiscard]] quint64 ReadBlock(quint64 position);

    NFileReaderPtr file;
    std::vector<NGroup> groups;
    quint64 maxMemory = 0;
    std::optional<NArchiveError> listError;
};

// Reads the files of a group. The segments without a name belong to the file before them.
class NZpaqFileSource final : public NByteSource
{
public:
    explicit NZpaqFileSource(NInputPtr input);

    // Goes to the next file. Returns false at the end.
    [[nodiscard]] bool NextFile();
    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    // Goes to the next segment, also in the blocks after this one.
    void NextSegment();

    NInputPtr input;
    std::unique_ptr<NZpaqBlock> block;
    std::optional<NZpaqBlock::NSegment> segment; // empty at the end
    bool isInFile = false;
};

NZpaqFileSource::NZpaqFileSource(NInputPtr input)
    : input(std::move(input))
{
    NextSegment();
}

void NZpaqFileSource::NextSegment()
{
    this->segment.reset();
    while(!this->segment && (this->block || !this->input->IsAtEnd()))
    {
        if(!this->block)
        {
            this->block = std::make_unique<NZpaqBlock>(this->input);
        }
        this->segment = this->block->Next();
        if(!this->segment)
        {
            this->block.reset();
        }
    }
}

bool NZpaqFileSource::NextFile()
{
    std::array<quint8, 4096> rest;
    while(Read(rest.data(), rest.size()) > 0)
    {
        // The model needs all data before the next file.
    }
    this->isInFile = this->segment.has_value();
    return this->isInFile;
}

size_t NZpaqFileSource::Read(quint8* out, size_t size)
{
    size_t count = 0;
    while(count == 0 && this->isInFile)
    {
        count = this->block->Read(out, size);
        if(count == 0)
        {
            NextSegment();
            this->isInFile = this->segment && this->segment->name.isEmpty();
        }
    }
    return count;
}

NZpaqReader::NZpaqReader(NFileReaderPtr file)
    : file(std::move(file))
{
    quint64 position = 0;
    while(position < this->file->GetSize() && !this->listError)
    {
        try
        {
            position += ReadBlock(position);
        }
        catch(const NArchiveError& error)
        {
            if(this->entries.isEmpty() || error.GetKind() == NArchiveErrorKind::CANCELED)
            {
                throw;
            }
            this->listError = error;
        }
    }
}

quint64 NZpaqReader::ReadBlock(quint64 position)
{
    static const QByteArray digits = QByteArrayLiteral("0123456789");
    const NInputPtr input = MakeInput(std::make_unique<NFileSource>(this->file, position, this->file->GetSize() - position));
    NZpaqBlock block(input);
    this->maxMemory = std::max(this->maxMemory, block.GetMemory());
    bool isFirst = true;
    while(const std::optional<NZpaqBlock::NSegment> segment = block.Next())
    {
        const bool isNewFile = !segment->name.isEmpty() || this->entries.isEmpty();
        if(isFirst && isNewFile)
        {
            this->groups.push_back({ position, 0, this->entries.size(), 0 });
        }
        isFirst = false;
        if(isNewFile)
        {
            NArchiveEntry& entry = this->entries.emplace_back();
            entry.path = segment->name.isEmpty() ? QFileInfo(this->file->GetPath()).completeBaseName() : NNameDecoder::Decode(QByteArray(segment->name).replace('\\', '/'));
            this->groups.back().entryCount++;
        }
        // Most programs write the size as a comment.
        qsizetype digitCount = 0;
        while(digitCount < segment->comment.size() && digits.contains(segment->comment.at(digitCount)))
        {
            digitCount++;
        }
        bool isKnown = false;
        const qint64 size = segment->comment.first(digitCount).toLongLong(&isKnown);
        qint64& total = this->entries.back().size;
        total = isKnown && total != NArchiveEntry::UNKNOWN_SIZE && size <= std::numeric_limits<qint64>::max() - total ? total + size : NArchiveEntry::UNKNOWN_SIZE;
        block.Skip();
    }
    const quint64 size = input->GetOffset();
    if(!this->groups.empty())
    {
        this->groups.back().size = position + size - this->groups.back().offset;
    }
    return size;
}

size_t NZpaqReader::GetGroupCount() const
{
    return this->groups.size();
}

quint64 NZpaqReader::GetGroupMemory() const
{
    return this->maxMemory;
}

std::optional<NArchiveError> NZpaqReader::GetListError() const
{
    return this->listError;
}

void NZpaqReader::ReadGroup(size_t group, NEntrySink& sink) const
{
    const NGroup& info = this->groups[group];
    NZpaqFileSource source(MakeInput(std::make_unique<NFileSource>(this->file, info.offset, info.size)));
    for(qsizetype index = 0; index < info.entryCount; index++)
    {
        if(!source.NextFile())
        {
            ThrowDamaged();
        }
        sink.WriteEntry(info.firstEntry + index, source);
    }
}

bool HasMark(const NFileReader& file)
{
    const QByteArray mark = NZpaqBlock::GetMark();
    const QByteArray start = file.Peek(0, static_cast<size_t>(mark.size()));
    const bool hasMark = start == mark || start.startsWith(mark.sliced(NZpaqBlock::LOCATOR_SIZE));
    return hasMark;
}

}

QStringList NZpaqFormat::GetSuffixes() const
{
    return { QStringLiteral("zpaq") };
}

bool NZpaqFormat::IsMatch(const NFileReader& file) const
{
    constexpr quint64 MIN_ENCRYPTED_SIZE = 64;
    // An encrypted archive looks random, so only the name tells.
    const bool isMatch = HasMark(file) || (file.GetSize() >= MIN_ENCRYPTED_SIZE && file.GetPath().endsWith(QLatin1StringView(".zpaq"), Qt::CaseInsensitive));
    return isMatch;
}

NArchiveReaderPtr NZpaqFormat::Open(const NFileReaderPtr& file) const
{
    const NFileReaderPtr plain = HasMark(*file) ? file : NZpaqCipher::Open(file);
    if(!HasMark(*plain))
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    NZpaqBlock first(MakeInput(std::make_unique<NFileSource>(plain, 0, plain->GetSize())));
    const std::optional<NZpaqBlock::NSegment> segment = first.Next();
    NArchiveReaderPtr reader;
    if(segment && NZpaqJournal::IsMatch(*segment))
    {
        reader = NZpaqJournal::Open(plain);
    }
    else
    {
        reader = std::make_unique<NZpaqReader>(plain);
    }
    return reader;
}

}
