#include "NCpioSource.h"

#include "NArchiveError.h"
#include "NHashSource.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 ALIGNMENT = 4;

}

NCpioSource::NCpioSource(const QList<NPackItem>& items, const NPackInput& input)
    : items(items)
    , input(input)
{
}

quint64 NCpioSource::GetPos() const
{
    return this->writtenSize;
}

const std::vector<QByteArray>& NCpioSource::GetHashes() const
{
    return this->hashes;
}

quint32 NCpioSource::GetMode(const NPackItem& item)
{
    constexpr quint32 FILE_MODE = 0100644;
    constexpr quint32 PROGRAM_MODE = 0100755;
    constexpr quint32 FOLDER_MODE = 0040755;
    constexpr quint32 LINK_MODE = 0120777;
    const quint32 mode = item.IsLink() ? LINK_MODE : item.isDirectory ? FOLDER_MODE
                                                 : item.isExecutable  ? PROGRAM_MODE
                                                                      : FILE_MODE;
    return mode;
}

size_t NCpioSource::Read(quint8* out, size_t size)
{
    size_t count = 0;
    while(count == 0 && size > 0)
    {
        if(this->pendingPos < this->pending.size())
        {
            count = std::min(size, static_cast<size_t>(this->pending.size() - this->pendingPos));
            std::memcpy(out, this->pending.constData() + this->pendingPos, count);
            this->pendingPos += static_cast<qsizetype>(count);
            continue;
        }
        this->pending.clear();
        this->pendingPos = 0;
        if(this->current)
        {
            count = this->current->Read(out, size);
            if(count == 0)
            {
                this->hashes.back() = this->hash.result();
                this->current.reset();
                Align();
            }
        }
        else if(this->nextItem < this->items.size())
        {
            const NPackItem& item = this->items.at(this->nextItem++);
            AddHeader(item.path.toUtf8(), &item, static_cast<quint32>(this->nextItem));
            this->hashes.emplace_back();
            if(NPackInput::GetSize(item) > 0)
            {
                this->hash.reset();
                this->current = std::make_unique<NHashSource>(this->input.Open(item), this->hash);
            }
        }
        else if(!this->isEndAdded)
        {
            this->isEndAdded = true;
            AddHeader(QByteArrayLiteral("TRAILER!!!"), nullptr, 0);
        }
        else
        {
            break;
        }
    }
    this->writtenSize += count;
    return count;
}

void NCpioSource::Align()
{
    this->pending.append(static_cast<qsizetype>((0 - this->writtenSize - static_cast<quint64>(this->pending.size())) % ALIGNMENT), '\0');
}

void NCpioSource::AddHeader(const QByteArray& name, const NPackItem* item, quint32 number)
{
    constexpr int DIGITS = 8;
    const quint64 size = item ? NPackInput::GetSize(*item) : 0;
    if(size > std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const quint32 modified = item ? static_cast<quint32>(std::clamp<qint64>(NTimeEncoder::ToUnix(item->modified), 0, std::numeric_limits<quint32>::max())) : 0;
    const quint32 linkCount = item && item->isDirectory ? 2 : 1;
    const std::array<quint32, 13> fields{ number, item ? GetMode(*item) : 0, 0, 0, linkCount, modified, static_cast<quint32>(size), 0, 0, 0, 0, static_cast<quint32>(name.size()) + 1, 0 };
    this->pending += "070701";
    for(const quint32 field : fields)
    {
        this->pending += QByteArray::number(field, 16).rightJustified(DIGITS, '0');
    }
    this->pending += name + '\0';
    Align();
}

}
