#include "NPackedReader.h"

#include <QHash>

#include "NAheadSource.h"
#include "NEntrySource.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NSparseSource.h"

namespace NoAdZip
{

namespace
{

// The size of a hash says which one it is.
QCryptographicHash::Algorithm GetAlgorithm(const QByteArray& hash)
{
    constexpr std::array ALGORITHMS{ QCryptographicHash::Md5, QCryptographicHash::Sha1, QCryptographicHash::Sha256 };
    const auto* const algorithm = std::ranges::find(ALGORITHMS, hash.size(), [](QCryptographicHash::Algorithm candidate)
                                                    {
                                                        const qsizetype size = QCryptographicHash::hashLength(candidate);
                                                        return size;
                                                    });
    return algorithm == ALGORITHMS.end() ? QCryptographicHash::Sha1 : *algorithm;
}

}

void NPackedReader::AddStream(NOpenStream open, quint64 memory)
{
    this->streams.push_back({ std::move(open), {} });
    this->maxMemory = std::max(this->maxMemory, memory);
}

void NPackedReader::AddFile(NArchiveEntry entry, NPackedFile file)
{
    this->entries.push_back(std::move(entry));
    this->streams.back().files.push_back({ this->entries.size() - 1, std::move(file) });
}

void NPackedReader::AddFile(NArchiveEntry entry, std::optional<quint64> size, std::optional<quint32> crc, NOpenStream open, quint64 memory)
{
    AddStream(std::move(open), memory);
    AddFile(std::move(entry), NPackedFile{ 0, size, crc, {}, {}, {} });
}

void NPackedReader::AddEntry(NArchiveEntry entry)
{
    if(entry.isDirectory || !entry.linkTarget.isEmpty())
    {
        this->entries.push_back(std::move(entry));
    }
    else
    {
        AddFile(std::move(entry), 0, std::nullopt, []
                {
                    NSourcePtr source = std::make_unique<NMemorySource>(QByteArray());
                    return source;
                });
    }
}

void NPackedReader::MakeHardLink(qsizetype entry, qsizetype target)
{
    NArchiveEntry& link = this->entries[entry];
    link.isHardLink = true;
    link.linkTarget = this->entries.at(target).path;
    link.size = this->entries.at(target).size;
}

void NPackedReader::SplitStreams(const NOpenPart& openPart)
{
    std::vector<NStream> parts;
    for(NStream& stream : this->streams)
    {
        for(NFileItem& item : stream.files)
        {
            const quint64 offset = item.file.offset;
            const quint64 size = item.file.size.value_or(0);
            item.file.offset = 0;
            NStream part;
            part.open = [openPart, offset, size]
            {
                NSourcePtr source = openPart(offset, size);
                return source;
            };
            part.files.push_back(std::move(item));
            parts.push_back(std::move(part));
        }
    }
    this->streams = std::move(parts);
    this->maxMemory = 0;
}

QByteArray NPackedReader::ReadFile(qsizetype entry, quint64 maxSize) const
{
    QByteArray data;
    for(const NStream& stream : this->streams)
    {
        const auto item = std::ranges::find(stream.files, entry, &NFileItem::entry);
        if(item != stream.files.end())
        {
            const NSourcePtr source = stream.open();
            source->Skip(item->file.offset);
            NEntrySource file(*source, item->file.size, item->file.crc);
            data = NGamePack::ReadAll(file, maxSize);
            break;
        }
    }
    return data;
}

void NPackedReader::RemoveReplaced()
{
    QHash<QString, qsizetype> lastEntries;
    lastEntries.reserve(this->entries.size());
    for(qsizetype index = 0; index < this->entries.size(); index++)
    {
        lastEntries.insert(this->entries.at(index).path, index);
    }
    if(lastEntries.size() == this->entries.size())
    {
        return;
    }

    QList<NArchiveEntry> kept;
    std::vector<qsizetype> newIndexes(static_cast<size_t>(this->entries.size()), -1);
    for(qsizetype index = 0; index < this->entries.size(); index++)
    {
        if(lastEntries.value(this->entries.at(index).path) == index)
        {
            newIndexes[static_cast<size_t>(index)] = kept.size();
            kept.push_back(this->entries.at(index));
        }
    }
    this->entries = std::move(kept);
    for(NStream& stream : this->streams)
    {
        for(NFileItem& item : stream.files)
        {
            item.entry = newIndexes[static_cast<size_t>(item.entry)];
        }
        std::erase_if(stream.files, [](const NFileItem& item)
                      {
                          return item.entry < 0;
                      });
    }
}

void NPackedReader::SetListError(const NArchiveError& error)
{
    this->listError = error;
}

size_t NPackedReader::GetGroupCount() const
{
    return this->streams.size();
}

quint64 NPackedReader::GetGroupMemory() const
{
    return this->maxMemory;
}

std::optional<NArchiveError> NPackedReader::GetListError() const
{
    return this->listError;
}

void NPackedReader::CheckPassword() const
{
    // Some formats cannot tell a wrong password before the data makes no sense, so unpack the start of a file.
    constexpr size_t MAX_CHECK_SIZE = 1024 * 1024;
    const auto stream = std::ranges::find_if(this->streams, [this](const NStream& candidate)
                                             {
                                                 return !candidate.files.empty() && this->entries.at(candidate.files.front().entry).isEncrypted;
                                             });
    if(stream == this->streams.end())
    {
        return;
    }
    try
    {
        const NFileItem& item = stream->files.front();
        const NSourcePtr source = stream->open();
        NEntrySource data(*source, item.file.size, item.file.crc);
        const auto buffer = std::make_unique_for_overwrite<quint8[]>(MAX_CHECK_SIZE);
        static_cast<void>(data.ReadFully(buffer.get(), MAX_CHECK_SIZE));
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() == NArchiveErrorKind::DAMAGED || error.GetKind() == NArchiveErrorKind::CHECKSUM)
        {
            throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
        }
        const bool isKeyProblem = error.GetKind() == NArchiveErrorKind::KEY_NEEDED || error.GetKind() == NArchiveErrorKind::WRONG_KEY;
        if(isKeyProblem || error.GetKind() == NArchiveErrorKind::ENCRYPTED || error.GetKind() == NArchiveErrorKind::WRONG_PASSWORD)
        {
            throw;
        }
        // The rest is not about the password. Extracting reports it.
    }
}

void NPackedReader::ReadGroup(size_t group, NEntrySink& sink) const
{
    const NStream& stream = this->streams[group];
    if(stream.files.empty())
    {
        return;
    }
    const NFileItem& last = stream.files.back();
    const std::optional<quint64> streamSize = last.file.size ? std::optional(last.file.offset + *last.file.size) : std::nullopt;
    const NSourcePtr source = NAheadSource::Wrap(stream.open(), streamSize);
    quint64 position = 0;
    for(const NFileItem& item : stream.files)
    {
        const NArchiveEntry& entry = this->entries.at(item.entry);
        if(entry.isHardLink)
        {
            continue;
        }
        if(item.file.offset > position)
        {
            source->Skip(item.file.offset - position);
        }
        NEntrySource stored(*source, item.file.size, std::nullopt);
        const NSourcePtr filtered = item.file.filter ? item.file.filter(stored) : nullptr;
        NEntrySource data(filtered != nullptr ? *filtered : *source, item.file.size, item.file.crc);
        if(!item.file.hash.isEmpty())
        {
            data.SetChecksum(std::make_unique<NHashChecksum>(GetAlgorithm(item.file.hash), item.file.hash));
        }
        if(item.file.pieces.empty())
        {
            sink.WriteEntry(item.entry, data);
        }
        else
        {
            NSparseSource sparse(data, item.file.pieces, static_cast<quint64>(entry.size));
            sink.WriteEntry(item.entry, sparse);
        }
        if(filtered != nullptr)
        {
            stored.SkipRest();
        }
        else
        {
            data.SkipRest();
        }
        position = item.file.offset + item.file.size.value_or(0);
    }
}

}
