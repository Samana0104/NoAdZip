#include "NPalmDatabase.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

NPalmDatabase::NPalmDatabase(const NFileReaderPtr& file)
    : file(file)
{
    constexpr quint16 IS_RESOURCES = 1;
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Skip(NAME_SIZE);
    this->hasResources = (header.ReadBe16() & IS_RESOURCES) != 0;
    header.Seek(HEADER_SIZE - sizeof(quint16));
    const quint16 count = header.ReadBe16();
    const quint64 itemSize = this->hasResources ? RESOURCE_SIZE : RECORD_SIZE;
    NByteParser list(file->ReadBlock(HEADER_SIZE, count * itemSize));
    for(quint16 index = 0; index < count; index++)
    {
        NRecord record;
        if(this->hasResources)
        {
            constexpr quint64 RESOURCE_KIND_SIZE = 4;
            record.name = list.ReadBytes(RESOURCE_KIND_SIZE);
            record.name += QByteArray::number(list.ReadBe16()).rightJustified(5, '0');
            record.data.offset = list.ReadBe32();
        }
        else
        {
            record.name = QByteArray::number(index + 1).rightJustified(5, '0');
            record.data.offset = list.ReadBe32();
            list.Skip(sizeof(quint32)); // flags and a number
        }
        const quint64 start = this->records.empty() ? HEADER_SIZE + count * itemSize : this->records.back().data.offset;
        if(record.data.offset < start || record.data.offset > file->GetSize())
        {
            ThrowDamaged();
        }
        if(!this->records.empty())
        {
            this->records.back().data.size = record.data.offset - start;
        }
        this->records.push_back(std::move(record));
    }
    if(!this->records.empty())
    {
        this->records.back().data.size = file->GetSize() - this->records.back().data.offset;
    }
}

QByteArray NPalmDatabase::GetKind(const NFileReader& file)
{
    const QByteArray kind = file.Peek(KIND_POS, KIND_SIZE);
    return kind;
}

bool NPalmDatabase::IsValid(const NFileReader& file)
{
    constexpr quint64 MAX_GAP = 2;
    const QByteArray header = file.Peek(0, HEADER_SIZE);
    const qsizetype nameSize = header.indexOf('\0');
    const bool isText = std::ranges::all_of(GetKind(file), [](const char letter)
                                            {
                                                return letter >= ' ' && letter <= '~';
                                            });
    if(header.size() != HEADER_SIZE || nameSize <= 0 || nameSize >= static_cast<qsizetype>(NAME_SIZE) || !isText)
    {
        return false;
    }
    // The first record follows the list.
    const quint64 count = qFromBigEndian<quint16>(header.constData() + HEADER_SIZE - sizeof(quint16));
    const auto isNext = [&file, count](const quint64 itemSize, const quint64 placePos)
    {
        const QByteArray place = file.Peek(HEADER_SIZE + placePos, sizeof(quint32));
        const quint64 end = HEADER_SIZE + count * itemSize;
        const quint32 start = place.size() == sizeof(quint32) ? qFromBigEndian<quint32>(place.constData()) : 0;
        return start >= end && start <= end + MAX_GAP && start <= file.GetSize();
    };
    return count > 0 && (isNext(RECORD_SIZE, 0) || isNext(RESOURCE_SIZE, RESOURCE_SIZE - sizeof(quint32)));
}

bool NPalmDatabase::HasResources() const
{
    return this->hasResources;
}

const std::vector<NPalmDatabase::NRecord>& NPalmDatabase::GetRecords() const
{
    return this->records;
}

QByteArray NPalmDatabase::Read(const size_t index) const
{
    constexpr quint64 MAX_SIZE = 64 * 1024 * 1024;
    QByteArray bytes;
    if(index < this->records.size())
    {
        const NExtent& data = this->records[index].data;
        if(data.size > MAX_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        bytes = this->file->ReadBlock(data.offset, data.size);
    }
    return bytes;
}

}
