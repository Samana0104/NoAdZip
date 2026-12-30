#include "NTarSource.h"

#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MODE_FILE = 0644;
constexpr quint32 MODE_EXECUTABLE = 0755;
constexpr quint32 MODE_LINK = 0777;
constexpr char TYPE_FILE = '0';
constexpr char TYPE_LINK = '2';
constexpr char TYPE_DIRECTORY = '5';
constexpr char TYPE_EXTENDED = 'x';

// Where the fields are in a header
constexpr qsizetype NAME_SIZE = 100;
constexpr qsizetype MODE_POS = 100;
constexpr qsizetype OWNER_POS = 108;
constexpr qsizetype GROUP_POS = 116;
constexpr qsizetype SIZE_POS = 124;
constexpr qsizetype MODIFIED_POS = 136;
constexpr qsizetype CHECKSUM_POS = 148;
constexpr qsizetype TYPE_POS = 156;
constexpr qsizetype LINK_POS = 157;
constexpr qsizetype MAGIC_POS = 257;
constexpr quint64 MAX_NUMBER = (1ULL << 33) - 1; // 11 octal digits
constexpr quint64 RECORD_SIZE = 10240;           // archives are a multiple of this long

void PutOctal(QByteArray& header, qsizetype pos, int digits, quint64 value)
{
    const QByteArray text = QByteArray::number(value, 8).rightJustified(digits, '0');
    header.replace(pos, digits, text);
}

bool IsPlain(const QByteArray& text)
{
    return text.size() <= NAME_SIZE && std::all_of(text.begin(), text.end(), [](char letter)
                                                   {
                                                       return letter >= ' ' && letter < 0x7F;
                                                   });
}

// "length key=value\n". The length also counts its own digits.
QByteArray MakeRecord(const QByteArray& key, const QByteArray& value)
{
    const QByteArray text = ' ' + key + '=' + value + '\n';
    qsizetype size = text.size();
    qsizetype digits = 0;
    while(QByteArray::number(size).size() != digits)
    {
        digits = QByteArray::number(size).size();
        size = text.size() + digits;
    }
    return QByteArray::number(size) + text;
}

}

NTarSource::NTarSource(const QList<NPackItem>& items, const NPackInput& input)
    : items(items)
    , input(input)
{
}

size_t NTarSource::Read(quint8* out, size_t size)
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
                this->current.reset();
                this->pending.fill('\0', static_cast<qsizetype>(this->padding));
            }
        }
        else if(this->nextItem < this->items.size())
        {
            StartNext();
        }
        else if(!this->isEndAdded)
        {
            // Two empty blocks, then more to fill the record
            this->isEndAdded = true;
            const quint64 end = this->writtenSize + 2 * BLOCK_SIZE;
            const quint64 total = (end + RECORD_SIZE - 1) / RECORD_SIZE * RECORD_SIZE;
            this->pending.fill('\0', static_cast<qsizetype>(total - this->writtenSize));
        }
        else
        {
            break;
        }
    }
    this->writtenSize += count;
    return count;
}

void NTarSource::StartNext()
{
    const NPackItem& item = this->items.at(this->nextItem++);
    const QByteArray name = item.path.toUtf8() + (item.isDirectory ? "/" : "");
    const QByteArray linkTarget = item.linkTarget.toUtf8();
    const quint64 size = item.isDirectory || item.IsLink() ? 0 : item.size;
    const qint64 modified = NTimeEncoder::ToUnix(item.modified);

    QByteArray records;
    if(!IsPlain(name))
    {
        records += MakeRecord(QByteArrayLiteral("path"), name);
    }
    if(!IsPlain(linkTarget))
    {
        records += MakeRecord(QByteArrayLiteral("linkpath"), linkTarget);
    }
    if(size > MAX_NUMBER)
    {
        records += MakeRecord(QByteArrayLiteral("size"), QByteArray::number(size));
    }
    if(modified < 0)
    {
        records += MakeRecord(QByteArrayLiteral("mtime"), QByteArray::number(modified));
    }
    if(!records.isEmpty())
    {
        AddExtended(records);
    }

    const char type = item.IsLink() ? TYPE_LINK : item.isDirectory ? TYPE_DIRECTORY
                                                                   : TYPE_FILE;
    const quint32 mode = item.IsLink() ? MODE_LINK : item.isDirectory || item.isExecutable ? MODE_EXECUTABLE
                                                                                           : MODE_FILE;
    AddHeader(name, linkTarget, size, modified, mode, type);
    if(size > 0)
    {
        this->current = this->input.Open(item);
        this->padding = static_cast<size_t>((BLOCK_SIZE - size % BLOCK_SIZE) % BLOCK_SIZE);
    }
}

void NTarSource::AddExtended(const QByteArray& records)
{
    AddHeader(QByteArrayLiteral("PaxHeader"), {}, static_cast<quint64>(records.size()), 0, MODE_FILE, TYPE_EXTENDED);
    this->pending += records;
    this->pending.append((BLOCK_SIZE - records.size() % BLOCK_SIZE) % BLOCK_SIZE, '\0');
}

void NTarSource::AddHeader(const QByteArray& name, const QByteArray& linkTarget, quint64 size, qint64 modified, quint32 mode, char type)
{
    QByteArray header(BLOCK_SIZE, '\0');
    const QByteArray shortName = name.first(std::min(name.size(), NAME_SIZE));
    const QByteArray shortTarget = linkTarget.first(std::min(linkTarget.size(), NAME_SIZE));
    header.replace(0, shortName.size(), shortName);
    PutOctal(header, MODE_POS, 7, mode);
    PutOctal(header, OWNER_POS, 7, 0);
    PutOctal(header, GROUP_POS, 7, 0);
    PutOctal(header, SIZE_POS, 11, size <= MAX_NUMBER ? size : 0);
    PutOctal(header, MODIFIED_POS, 11, static_cast<quint64>(std::max<qint64>(modified, 0)));
    header[TYPE_POS] = type;
    header.replace(LINK_POS, shortTarget.size(), shortTarget);
    header.replace(MAGIC_POS, 8, QByteArray("ustar\00000", 8));

    // The checksum counts its own field as spaces.
    header.replace(CHECKSUM_POS, 8, QByteArray(8, ' '));
    quint32 checksum = 0;
    for(const char byte : header)
    {
        checksum += static_cast<quint8>(byte);
    }
    PutOctal(header, CHECKSUM_POS, 6, checksum);
    header[CHECKSUM_POS + 6] = '\0';
    this->pending += header;
}

}
