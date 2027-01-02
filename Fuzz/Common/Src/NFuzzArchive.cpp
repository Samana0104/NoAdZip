#include "NFuzzArchive.h"

#include <QtEndian>

#include "NSpareThreads.h"

namespace NoAdZip
{

namespace
{

constexpr size_t READ_SIZE = 64 * 1024;
constexpr quint64 MAX_UNPACKED_SIZE = 1024 * 1024; // of the whole archive
constexpr size_t MAX_GROUP_COUNT = 64;

// Reads and drops the data, up to a limit.
class NDrainSink final : public NEntrySink
{
public:
    void WriteEntry([[maybe_unused]] qsizetype index, NByteSource& data) override
    {
        try
        {
            while(true)
            {
                const size_t count = data.Read(this->buffer.data(), this->buffer.size());
                if(count == 0)
                {
                    break;
                }
                this->size += count;
                if(this->size > MAX_UNPACKED_SIZE)
                {
                    throw NArchiveError(NArchiveErrorKind::CANCELED);
                }
            }
        }
        catch(const NArchiveError& error)
        {
            // NExtractor also goes on after a wrong checksum.
            if(error.GetKind() != NArchiveErrorKind::CHECKSUM)
            {
                throw;
            }
        }
    }

    [[nodiscard]] bool IsFull() const
    {
        return this->size > MAX_UNPACKED_SIZE;
    }

private:
    std::vector<quint8> buffer = std::vector<quint8>(READ_SIZE);
    quint64 size = 0;
};

// Keeps all helper threads away, because the same input must always do the same.
void StopSpareThreads()
{
    static const std::vector<std::unique_ptr<NSpareThreads::NBusy>> BUSY = []
    {
        std::vector<std::unique_ptr<NSpareThreads::NBusy>> busy;
        for(size_t index = 0; index < NSpareThreads::GetMaxCount(); index++)
        {
            busy.push_back(std::make_unique<NSpareThreads::NBusy>());
        }
        return busy;
    }();
}

}

NFileReaderPtr NFuzzArchive::MakeFile(quint64 size, const NReadAt& read)
{
    StopSpareThreads();
    // The callback supplies all bytes. Use a linked resource for the parent on every OS.
    // Do not let a missing backing file turn every test into a silently rejected input.
    static const NFileReaderPtr EMPTY = []
    {
        try
        {
            auto parent = std::make_shared<NFileReader>(QStringLiteral(":/Res/Locale/en-us.csv"));
            parent->Clear();
            return parent;
        }
        catch(const NArchiveError&)
        {
            qFatal("Cannot initialize the in-memory archive reader");
        }
    }();
    NFileReaderPtr file = std::make_shared<NFileReader>(EMPTY, size, read);
    return file;
}

NFileReaderPtr NFuzzArchive::MakeFile(std::span<const quint8> data)
{
    NFileReaderPtr file = MakeFile(data.size(), [data](quint64 offset, quint8* out, size_t size)
                                   {
                                       const size_t start = static_cast<size_t>(std::min<quint64>(offset, data.size()));
                                       const size_t count = std::min(size, data.size() - start);
                                       std::memcpy(out, data.data() + start, count);
                                       return count;
                                   });
    return file;
}

void NFuzzArchive::Run(const NArchiveFormat& format, std::span<const quint8> data, const QString& password)
{
    if(!data.empty())
    {
        const NFileReaderPtr file = MakeFile(data);
        file->SetPassword(password);
        Run(format, file);
    }
}

void NFuzzArchive::Run(const NArchiveFormat& format, const NFileReaderPtr& file)
{
    try
    {
        if(!format.IsMatch(*file))
        {
            return;
        }
        const NArchiveReaderPtr reader = format.Open(file);
        reader->CheckPassword();
        NDrainSink sink;
        const size_t groupCount = std::min(reader->GetGroupCount(), MAX_GROUP_COUNT);
        for(size_t group = 0; group < groupCount && !sink.IsFull(); group++)
        {
            try
            {
                reader->ReadGroup(group, sink);
            }
            catch(const NArchiveError&)
            {
                // The other groups can still be fine.
            }
        }
    }
    catch(const NArchiveError&)
    {
        // The usual end for made-up data
    }
}

void NFuzzArchive::RunImage(const NArchiveFormat& format, std::span<const quint8> sectors)
{
    std::vector<quint8> image(IMAGE_SIZE);
    while(sectors.size() > sizeof(quint16))
    {
        const size_t number = qFromLittleEndian<quint16>(sectors.data()) % (IMAGE_SIZE / SECTOR_SIZE);
        sectors = sectors.subspan(sizeof(quint16));
        const size_t count = std::min(sectors.size(), SECTOR_SIZE);
        std::memcpy(image.data() + number * SECTOR_SIZE, sectors.data(), count);
        sectors = sectors.subspan(count);
    }
    Run(format, image);
}

void NFuzzArchive::RunBlocks(const NArchiveFormat& format, std::span<const quint8> blocks, quint64 maxSize)
{
    if(blocks.size() <= sizeof(quint32) + 1)
    {
        return;
    }
    const quint64 size = std::min<quint64>(qFromLittleEndian<quint32>(blocks.data()), maxSize);
    const quint8 fill = blocks[sizeof(quint32)];
    blocks = blocks.subspan(sizeof(quint32) + 1);
    std::unordered_map<quint64, std::span<const quint8>> parts;
    while(blocks.size() > sizeof(quint32))
    {
        const quint64 number = qFromLittleEndian<quint32>(blocks.data());
        blocks = blocks.subspan(sizeof(quint32));
        const size_t count = std::min(blocks.size(), BLOCK_SIZE);
        parts.insert_or_assign(number, blocks.first(count));
        blocks = blocks.subspan(count);
    }
    const auto read = [&parts, size, fill](quint64 offset, quint8* out, size_t length)
    {
        const size_t count = static_cast<size_t>(std::min<quint64>(length, size - std::min(offset, size)));
        std::memset(out, fill, count);
        for(size_t done = 0; done < count;)
        {
            const quint64 number = (offset + done) / BLOCK_SIZE;
            const size_t start = static_cast<size_t>((offset + done) % BLOCK_SIZE);
            const size_t piece = std::min(BLOCK_SIZE - start, count - done);
            const auto part = parts.find(number);
            if(part != parts.end() && start < part->second.size())
            {
                std::memcpy(out + done, part->second.data() + start, std::min(piece, part->second.size() - start));
            }
            done += piece;
        }
        return count;
    };
    const NFileReaderPtr file = MakeFile(size, read);
    file->SetPassword(QStringLiteral("password")); // for disks that are encrypted
    Run(format, file);
}

QByteArray NFuzzArchive::PackBlocks(const QByteArray& image)
{
    constexpr qsizetype SIZE = static_cast<qsizetype>(BLOCK_SIZE);
    const auto addNumber = [](QByteArray& data, qsizetype number)
    {
        std::array<char, sizeof(quint32)> bytes;
        qToLittleEndian(static_cast<quint32>(number), bytes.data());
        data.append(bytes.data(), bytes.size());
    };
    const char fill = image.endsWith('\xFF') ? '\xFF' : '\0'; // flash memory is full of ones
    const QByteArray empty(SIZE, fill);
    QByteArray packed;
    addNumber(packed, image.size());
    packed += fill;
    for(qsizetype offset = 0; offset < image.size(); offset += SIZE)
    {
        const QByteArray block = image.mid(offset, SIZE);
        if(!empty.startsWith(block))
        {
            addNumber(packed, offset / SIZE);
            packed += block;
        }
    }
    return packed;
}

QByteArray NFuzzArchive::PackImage(const QByteArray& image)
{
    constexpr qsizetype SIZE = static_cast<qsizetype>(SECTOR_SIZE);
    const QByteArray zeros(SIZE, '\0');
    const QByteArray unused(SIZE, '\xFF'); // the empty journal of NTFS
    QByteArray packed;
    for(qsizetype offset = 0; offset < image.size(); offset += SIZE)
    {
        const QByteArray sector = image.mid(offset, SIZE);
        if(sector != zeros && sector != unused)
        {
            std::array<char, sizeof(quint16)> number;
            qToLittleEndian(static_cast<quint16>(offset / SIZE), number.data());
            packed.append(number.data(), number.size());
            packed += sector;
        }
    }
    return packed;
}

}
