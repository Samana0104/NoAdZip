#include "NPsarcWriter.h"

#include <QCryptographicHash>

#include "NByteBuilder.h"
#include "NChunkPacker.h"
#include "NLzmaPacker.h"
#include "NPackField.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView METHOD{ "method" };
constexpr QLatin1StringView ZLIB{ "zlib" };
constexpr QLatin1StringView LZMA{ "lzma" };
constexpr quint32 BLOCK_SIZE = 64 * 1024;

[[nodiscard]] std::vector<quint8> PackLzma(std::span<const quint8> block, NPackLevel level)
{
    NLzmaPacker::NSettings settings = NLzmaPacker::GetSettings(level);
    settings.dictionarySize = BLOCK_SIZE;
    NByteBuilder packed;
    packed.AddU8(settings.props.ToByte());
    packed.AddLe(settings.dictionarySize);
    packed.AddLe(static_cast<quint64>(block.size()));
    packed.AddBytes(NLzmaPacker(block, settings).PackLzma(false));
    return packed.GetBytes();
}

void AddLong(NByteBuilder& bytes, quint64 value)
{
    constexpr int HIGH_SHIFT = 32;
    bytes.AddU8(NPackField::Fit<quint8>(value >> HIGH_SHIFT));
    bytes.AddBe(static_cast<quint32>(value));
}

}

QStringList NPsarcWriter::GetSuffixes() const
{
    return { QStringLiteral("psarc") };
}

QList<NPackSlot> NPsarcWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        { METHOD, NSlotKind::CHOICE, {}, false, { ZLIB, LZMA }, ZLIB }
    };
}

bool NPsarcWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NPsarcWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint16 MAJOR_VERSION = 1;
    constexpr quint16 MINOR_VERSION = 4;
    constexpr quint32 HEADER_SIZE = 32;
    constexpr quint32 ITEM_SIZE = 30;
    constexpr qsizetype HASH_SIZE = 16;
    const bool isLzma = job.values.value(METHOD) == LZMA;
    QList<NPackItem> files = job.GetFiles();
    QByteArrayList names;
    for(const NPackItem& file : files)
    {
        names.push_back(NPackField::GetPath(file, '/'));
    }
    files.push_front(NPackItem::Make({}, names.join('\n')));
    names.push_front({});

    quint64 blockCount = 0;
    for(const NPackItem& file : files)
    {
        blockCount += (NPackInput::GetSize(file) + BLOCK_SIZE - 1) / BLOCK_SIZE;
    }
    const quint32 listEnd = NPackField::Fit<quint32>(HEADER_SIZE + static_cast<quint64>(files.size()) * ITEM_SIZE + blockCount * sizeof(quint16));
    out.Write(std::vector<quint8>(listEnd));

    struct NPlace
    {
        quint32 firstBlock = 0;
        quint64 offset = 0;
    };
    std::vector<NPlace> places(static_cast<size_t>(files.size()));
    NByteBuilder sizes;
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    for(size_t index = 0; index < places.size(); index++)
    {
        pool.Add([&places, &sizes, &out, index]
                 {
                     return [&places, &sizes, &out, index]
                     {
                         places[index] = { NPackField::Fit<quint32>(sizes.GetBytes().size() / sizeof(quint16)), out.GetPos() };
                     };
                 });
        const auto pack = [isLzma, level = job.level](std::span<const quint8> block)
        {
            const std::vector<quint8> packed = isLzma ? PackLzma(block, level) : NZlibEncoder::Pack(block, level);
            return packed;
        };
        const auto use = [&sizes, &out](std::span<const quint8> block, std::vector<quint8>& packed)
        {
            const std::span<const quint8> stored = packed.empty() ? block : std::span<const quint8>(packed);
            sizes.AddBe(static_cast<quint16>(stored.size())); // A whole block becomes 0.
            out.Write(stored);
        };
        const NSourcePtr source = input.Open(files.at(static_cast<qsizetype>(index)));
        NChunkPacker::Add(*source, BLOCK_SIZE, &input.GetMonitor(), pack, use, pool);
    }
    pool.Finish();

    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("PSAR"));
    header.AddBe(MAJOR_VERSION);
    header.AddBe(MINOR_VERSION);
    header.AddBytes(isLzma ? QByteArrayLiteral("lzma") : QByteArrayLiteral("zlib"));
    header.AddBe(listEnd);
    header.AddBe(ITEM_SIZE);
    header.AddBe(static_cast<quint32>(files.size()));
    header.AddBe(BLOCK_SIZE);
    header.AddBe(quint32{ 0 }); // The paths start at the folder of the pack.
    for(size_t index = 0; index < places.size(); index++)
    {
        const qsizetype number = static_cast<qsizetype>(index);
        header.AddBytes(index == 0 ? QByteArray(HASH_SIZE, '\0') : QCryptographicHash::hash(names.at(number), QCryptographicHash::Md5));
        header.AddBe(places[index].firstBlock);
        AddLong(header, NPackInput::GetSize(files.at(number)));
        AddLong(header, places[index].offset);
    }
    header.AddBytes(sizes.GetBytes());
    out.WriteAt(0, header.GetBytes());
}

}
