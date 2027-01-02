#include "NFileReader.h"

#include <QDir>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_BLOCK_SIZE = 512ULL * 1024 * 1024; // larger headers are damaged or hostile
constexpr int MAX_PART_COUNT = 999;
constexpr QLatin1StringView FIRST_PART_SUFFIX{ ".001" };

// "name.003" → "name.001", if that exists
QString FindFirstPart(const QString& path)
{
    const qsizetype baseSize = path.size() - FIRST_PART_SUFFIX.size();
    QString firstPath = path;
    if(baseSize > 0 && path.at(baseSize) == QLatin1Char('.') && std::all_of(path.cbegin() + baseSize + 1, path.cend(), [](QChar letter)
                                                                            {
                                                                                return letter >= QLatin1Char('0') && letter <= QLatin1Char('9');
                                                                            }))
    {
        const QString candidate = path.first(baseSize) + FIRST_PART_SUFFIX;
        firstPath = QFile::exists(candidate) ? candidate : path;
    }
    return firstPath;
}

}

NFileReader::NFileReader(const QString& path, const std::atomic_bool* isCanceled)
    : isCanceled(isCanceled)
{
    const QString firstPath = FindFirstPart(path);
    AddPart(firstPath);
    if(firstPath.endsWith(FIRST_PART_SUFFIX))
    {
        const QString base = firstPath.chopped(FIRST_PART_SUFFIX.size() - 1);
        for(int number = 2; number <= MAX_PART_COUNT; number++)
        {
            const QString next = base + QStringLiteral("%1").arg(number, 3, 10, QLatin1Char('0'));
            if(!QFile::exists(next))
            {
                break;
            }
            AddPart(next);
        }
    }
}

NFileReader::NFileReader(NFileReaderPtr container, const std::vector<NExtent>& extents)
    : container(std::move(container))
    , password(this->container->password)
{
    for(const NExtent& extent : extents)
    {
        this->pieces.push_back({ this->totalSize, extent });
        this->totalSize += extent.size;
    }
}

NFileReader::NFileReader(NFileReaderPtr container, quint64 size, NReadAt read)
    : container(std::move(container))
    , read(std::move(read))
    , password(this->container->password)
    , totalSize(size)
{
}

void NFileReader::AddPart(const QString& path, quint64 headSize, quint64 tailSize)
{
    if(this->container)
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, path);
    }
    NPart part;
    part.file = std::make_unique<QFile>(path);
    if(!part.file->open(QIODevice::ReadOnly | QIODevice::Unbuffered))
    {
        throw NArchiveError(NArchiveErrorKind::READ_FAILED, QDir::toNativeSeparators(path));
    }
    part.fileSize = static_cast<quint64>(part.file->size());
    part.modified = part.file->fileTime(QFileDevice::FileModificationTime);
    if(part.fileSize < headSize + tailSize)
    {
        ThrowDamaged();
    }
    part.start = this->totalSize;
    part.size = part.fileSize - headSize - tailSize;
    part.headSize = headSize;
    this->totalSize += part.size;
    this->parts.push_back(std::move(part));
}

void NFileReader::Clear()
{
    this->parts.clear();
    this->totalSize = 0;
}

void NFileReader::CutTail(quint64 size)
{
    if(this->container || size > this->parts.back().size)
    {
        ThrowDamaged();
    }
    this->parts.back().size -= size;
    this->totalSize -= size;
}

void NFileReader::SetPassword(const QString& newPassword)
{
    this->password = newPassword;
}

QString NFileReader::GetPassword() const
{
    const QString result = this->password.isEmpty() && this->container ? this->container->GetPassword() : this->password;
    if(result.isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::ENCRYPTED);
    }
    return result;
}

void NFileReader::SetKeys(const NKeyRing& newKeys)
{
    this->keys = newKeys;
}

QList<QByteArray> NFileReader::GetKeys(const QString& name) const
{
    const NFileReader* owner = this;
    while(owner->container)
    {
        owner = owner->container.get();
    }
    QList<QByteArray> result = owner->keys.GetKeys(name.section(QLatin1Char('/'), -1));
    const bool isSet = name.contains(QLatin1Char('/'));
    const std::optional<QByteArray> typed = isSet ? std::nullopt : NKeyRing::ReadKey(owner->password);
    if(typed)
    {
        result.removeAll(*typed);
        result.prepend(*typed);
    }
    if(result.isEmpty())
    {
        throw NArchiveError(isSet || owner->password.isEmpty() ? NArchiveErrorKind::KEY_NEEDED : NArchiveErrorKind::WRONG_KEY, name);
    }
    return result;
}

QList<QByteArray> NFileReader::GetKeys(const QString& name, qsizetype size) const
{
    QList<QByteArray> result = GetKeys(name);
    result.removeIf([size](const QByteArray& key)
                    {
                        return key.size() != size;
                    });
    if(result.isEmpty())
    {
        ThrowWrongKey(name);
    }
    return result;
}

void NFileReader::Release() const
{
    const std::scoped_lock lock(this->fileMutex);
    for(const NPart& part : this->parts)
    {
        part.file->close();
    }
}

void NFileReader::Reopen(const NPart& part)
{
    const bool isSame = part.file->open(QIODevice::ReadOnly | QIODevice::Unbuffered) && static_cast<quint64>(part.file->size()) == part.fileSize && part.file->fileTime(QFileDevice::FileModificationTime) == part.modified;
    if(!isSame)
    {
        part.file->close();
        throw NArchiveError(NArchiveErrorKind::READ_FAILED, QDir::toNativeSeparators(part.file->fileName()));
    }
}

QString NFileReader::GetPath() const
{
    if(this->container)
    {
        const QString path = this->container->GetPath();
        return path;
    }
    return this->parts.empty() ? QString() : this->parts.front().file->fileName();
}

quint64 NFileReader::GetSize() const
{
    return this->totalSize;
}

size_t NFileReader::GetPartCount() const
{
    return this->parts.size();
}

quint64 NFileReader::GetPartStart(size_t part) const
{
    if(part >= this->parts.size())
    {
        ThrowDamaged();
    }
    return this->parts[part].start;
}

quint64 NFileReader::GetReadBytes() const
{
    return this->readBytes;
}

void NFileReader::ResetReadBytes() const
{
    this->readBytes = 0;
}

size_t NFileReader::ReadPieces(quint64 offset, quint8* out, size_t size) const
{
    size_t done = 0;
    auto piece = std::ranges::upper_bound(this->pieces, offset, {}, &NPiece::start);
    if(piece != this->pieces.begin())
    {
        --piece;
    }
    while(done < size && piece != this->pieces.end() && offset >= piece->start)
    {
        const quint64 pieceOffset = offset - piece->start;
        if(pieceOffset < piece->extent.size)
        {
            const size_t wanted = static_cast<size_t>(std::min<quint64>(size - done, piece->extent.size - pieceOffset));
            const size_t count = this->container->ReadAt(piece->extent.offset + pieceOffset, out + done, wanted);
            done += count;
            offset += count;
            if(count < wanted)
            {
                break;
            }
        }
        ++piece;
    }
    return done;
}

size_t NFileReader::ReadAt(quint64 offset, quint8* out, size_t size) const
{
    if(this->container)
    {
        if(!this->read)
        {
            const size_t count = ReadPieces(offset, out, size);
            return count;
        }
        // read may stop earlier, such as at the end of a block.
        const size_t total = static_cast<size_t>(std::min<quint64>(size, this->totalSize - std::min(offset, this->totalSize)));
        size_t position = 0;
        size_t count = 0;
        do
        {
            count = position < total ? this->read(offset + position, out + position, total - position) : 0;
            position += count;
        } while(count > 0);
        return position;
    }
    if(this->isCanceled && *this->isCanceled)
    {
        throw NArchiveError(NArchiveErrorKind::CANCELED);
    }

    size_t done = 0;
    for(const NPart& part : this->parts)
    {
        if(done == size || offset < part.start)
        {
            break;
        }
        const quint64 partOffset = offset - part.start;
        if(partOffset >= part.size)
        {
            continue;
        }
        const size_t count = static_cast<size_t>(std::min<quint64>(size - done, part.size - partOffset));
        {
            const std::scoped_lock lock(this->fileMutex);
            if(!part.file->isOpen())
            {
                Reopen(part);
            }
            const bool isOk = part.file->seek(static_cast<qint64>(part.headSize + partOffset)) && part.file->read(reinterpret_cast<char*>(out + done), static_cast<qint64>(count)) == static_cast<qint64>(count);
            if(!isOk)
            {
                throw NArchiveError(NArchiveErrorKind::READ_FAILED, QDir::toNativeSeparators(part.file->fileName()));
            }
        }
        done += count;
        offset += count;
    }
    this->readBytes += done;
    return done;
}

QByteArray NFileReader::Peek(quint64 offset, size_t size) const
{
    QByteArray data(static_cast<qsizetype>(size), Qt::Uninitialized);
    const size_t count = ReadAt(offset, reinterpret_cast<quint8*>(data.data()), size);
    data.truncate(static_cast<qsizetype>(count));
    return data;
}

QByteArray NFileReader::ReadBlock(quint64 offset, quint64 size) const
{
    if(size > MAX_BLOCK_SIZE || offset > this->totalSize || size > this->totalSize - offset)
    {
        ThrowDamaged();
    }
    const QByteArray data = Peek(offset, static_cast<size_t>(size));
    // Parts of a damaged disk image can lie outside of the file that holds it.
    if(static_cast<quint64>(data.size()) != size)
    {
        ThrowDamaged();
    }
    return data;
}

}
