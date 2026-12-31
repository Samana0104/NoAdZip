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

NFileReaderPtr MakeFile(std::span<const quint8> data)
{
    static const NFileReaderPtr EMPTY = std::make_shared<NFileReader>(QStringLiteral("/dev/null"));
    NFileReaderPtr file = std::make_shared<NFileReader>(EMPTY, data.size(), [data](quint64 offset, quint8* out, size_t size)
                                                        {
                                                            const size_t start = static_cast<size_t>(std::min<quint64>(offset, data.size()));
                                                            const size_t count = std::min(size, data.size() - start);
                                                            std::memcpy(out, data.data() + start, count);
                                                            return count;
                                                        });
    return file;
}

}

void NFuzzArchive::Run(const NArchiveFormat& format, std::span<const quint8> data)
{
    StopSpareThreads();
    if(data.empty())
    {
        return;
    }
    try
    {
        const NFileReaderPtr file = MakeFile(data);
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
