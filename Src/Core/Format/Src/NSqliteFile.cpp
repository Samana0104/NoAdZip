#include "NSqliteFile.h"

#include <QStringDecoder>

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 100;
constexpr quint32 MIN_PAGE_SIZE = 512;
constexpr quint32 MAX_PAGE_SIZE = 65536;
constexpr quint32 MIN_USABLE_SIZE = 480;
constexpr quint8 LOG_VERSION = 2;

// The checksum of the log goes on from one frame to the next.
struct NLogSum
{
    quint32 first = 0;
    quint32 second = 0;

    void Add(const QByteArray& data, bool isBigEndian)
    {
        NByteParser words(data);
        while(words.GetLeft() > 0)
        {
            const quint32 word1 = isBigEndian ? words.ReadBe32() : words.ReadLe32();
            const quint32 word2 = isBigEndian ? words.ReadBe32() : words.ReadLe32();
            this->first += word1 + this->second;
            this->second += word2 + this->first;
        }
    }
};

}

bool NSqliteFile::IsMatch(const NFileReader& file)
{
    const bool isMatch = file.GetSize() >= HEADER_SIZE && file.Peek(0, 16) == QByteArrayLiteral("SQLite format 3\0");
    return isMatch;
}

NSqliteFile::NSqliteFile(NFileReaderPtr newFile)
    : file(std::move(newFile))
    , mainSize(this->file->GetSize())
{
    NByteParser header(this->file->ReadBlock(0, HEADER_SIZE));
    header.Seek(16);
    const quint32 size = header.ReadBe16();
    this->pageSize = size == 1 ? MAX_PAGE_SIZE : size;
    header.Skip(1);
    const quint8 readVersion = header.ReadU8();
    const quint8 reserved = header.ReadU8();
    header.Seek(56);
    this->encoding = header.ReadBe32();
    if(this->pageSize < MIN_PAGE_SIZE || !std::has_single_bit(this->pageSize) || this->pageSize - reserved < MIN_USABLE_SIZE)
    {
        ThrowDamaged();
    }
    this->usableSize = this->pageSize - reserved;
    if(readVersion == LOG_VERSION)
    {
        ReadLog();
    }
}

void NSqliteFile::ReadLog()
{
    constexpr quint64 LOG_HEADER_SIZE = 32;
    constexpr quint64 FRAME_HEADER_SIZE = 24;
    constexpr quint32 MAGIC = 0x377F0682; // the lowest bit tells the byte order of the checksums
    const QString logPath = this->file->GetPath() + QStringLiteral("-wal");
    if(!QFile::exists(logPath))
    {
        return;
    }
    this->file->AddPart(logPath); // now a part of the same file, so that it is closed together with it
    const quint64 end = this->file->GetSize();
    if(end - this->mainSize < LOG_HEADER_SIZE)
    {
        return;
    }
    const QByteArray headerBytes = this->file->ReadBlock(this->mainSize, LOG_HEADER_SIZE);
    NByteParser header(headerBytes);
    const quint32 magic = header.ReadBe32();
    const bool isBigEndian = (magic & 1) != 0;
    header.Skip(4);
    const quint32 logPageSize = header.ReadBe32();
    header.Skip(4);
    const QByteArray salt = header.ReadBytes(8);
    NLogSum sum;
    sum.Add(headerBytes.first(24), isBigEndian);
    if((magic & ~1U) != MAGIC || logPageSize != this->pageSize || header.ReadBe32() != sum.first || header.ReadBe32() != sum.second)
    {
        return; // SQLite ignores such a log, too
    }

    // Old frames can follow the new ones. They have another salt. Changes count only up to the last commit.
    QHash<quint32, quint64> pending;
    const quint64 frameSize = FRAME_HEADER_SIZE + this->pageSize;
    for(quint64 offset = this->mainSize + LOG_HEADER_SIZE; end - offset >= frameSize; offset += frameSize)
    {
        const QByteArray bytes = this->file->ReadBlock(offset, frameSize);
        NByteParser frame(bytes);
        const quint32 number = frame.ReadBe32();
        const bool isCommit = frame.ReadBe32() != 0;
        const bool isCurrent = frame.ReadBytes(salt.size()) == salt;
        sum.Add(bytes.first(8), isBigEndian);
        sum.Add(bytes.sliced(FRAME_HEADER_SIZE), isBigEndian);
        if(!isCurrent || number == 0 || frame.ReadBe32() != sum.first || frame.ReadBe32() != sum.second)
        {
            break;
        }
        pending.insert(number, offset + FRAME_HEADER_SIZE);
        if(isCommit)
        {
            this->newPages.insert(pending);
            pending.clear();
        }
    }
}

QByteArray NSqliteFile::ReadPage(quint32 number) const
{
    quint64 offset = (quint64{ number } - 1) * this->pageSize;
    const auto newPage = this->newPages.constFind(number);
    if(newPage != this->newPages.cend())
    {
        offset = newPage.value();
    }
    else if(number == 0 || offset + this->pageSize > this->mainSize)
    {
        ThrowDamaged();
    }
    const QByteArray page = this->file->ReadBlock(offset, this->pageSize);
    return page;
}

quint32 NSqliteFile::GetPageCount() const
{
    const quint64 count = this->mainSize / this->pageSize + static_cast<quint64>(this->newPages.size());
    return static_cast<quint32>(std::min<quint64>(count, std::numeric_limits<quint32>::max()));
}

quint32 NSqliteFile::GetUsableSize() const
{
    return this->usableSize;
}

QByteArray NSqliteFile::ToUtf8(const QByteArray& text) const
{
    constexpr quint32 UTF16_LE = 2;
    constexpr quint32 UTF16_BE = 3;
    QByteArray result = text;
    if(this->encoding == UTF16_LE || this->encoding == UTF16_BE)
    {
        QStringDecoder decoder(this->encoding == UTF16_LE ? QStringConverter::Utf16LE : QStringConverter::Utf16BE, QStringConverter::Flag::Stateless);
        const QString decoded = decoder(text);
        result = decoded.toUtf8();
    }
    return result;
}

}
