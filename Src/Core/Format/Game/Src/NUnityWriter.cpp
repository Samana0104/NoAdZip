#include "NUnityWriter.h"

#include <QVersionNumber>

#include "NByteBuilder.h"
#include "NChunkPacker.h"
#include "NLz4Encoder.h"
#include "NPackField.h"
#include "NPackLayout.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView SLOT_VERSION{ "version" };
constexpr quint32 METHOD_LZ4 = 3; // the slower kind, which is unpacked in the same way

struct NBlock
{
    quint32 size = 0;
    quint32 packedSize = 0;
    bool isPacked = false;
};

NByteBuilder MakeList(const std::vector<NBlock>& blocks, const QList<NPackItem>& files)
{
    constexpr qsizetype HASH_SIZE = 16;
    constexpr quint32 IS_ASSETS = 4;
    NByteBuilder list;
    list.AddBytes(QByteArray(HASH_SIZE, '\0'));
    list.AddBe(NPackField::Fit<quint32>(blocks.size()));
    for(const NBlock& block : blocks)
    {
        list.AddBe(block.size);
        list.AddBe(block.packedSize);
        list.AddBe(static_cast<quint16>(block.isPacked ? METHOD_LZ4 : 0));
    }
    list.AddBe(static_cast<quint32>(files.size()));
    quint64 offset = 0;
    for(const NPackItem& file : files)
    {
        // Pictures and sounds are kept apart from the assets that use them.
        const bool isResource = file.path.endsWith(QLatin1StringView(".resS")) || file.path.endsWith(QLatin1StringView(".resource"));
        list.AddBe(offset);
        list.AddBe(file.size);
        list.AddBe(isResource ? quint32{ 0 } : IS_ASSETS);
        list.AddBytes(file.path.toUtf8());
        list.AddU8(0);
        offset += file.size;
    }
    return list;
}

}

QStringList NUnityWriter::GetSuffixes() const
{
    return { QStringLiteral("unity3d"), QStringLiteral("assetbundle"), QStringLiteral("bundle"), QStringLiteral("ab") };
}

QList<NPackSlot> NUnityWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { .key = NPackSlot::MAIN, .patterns = {}, .isRequired = true, .choices = {}, .value = {} },
             { .key = SLOT_VERSION, .kind = NSlotKind::ONE_TEXT, .patterns = {}, .isRequired = true, .choices = {}, .value = QStringLiteral("2019.4.40f1") } };
}

void NUnityWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 OLD_FORMAT = 6;
    constexpr quint32 ALIGNED_FORMAT = 7;
    constexpr size_t ALIGNMENT = 16;
    const QVersionNumber FIRST_ALIGNED(2019, 4, 15);
    constexpr size_t BLOCK_SIZE = 128 * 1024;
    constexpr quint32 HAS_ONE_LIST = 0x40; // of blocks and files
    constexpr quint32 IS_LIST_AT_END = 0x80;
    const QList<NPackItem> files = job.GetFiles(NPackSlot::MAIN);
    const QByteArray version = job.values.value(SLOT_VERSION).toUtf8();
    const bool isAligned = QVersionNumber::fromString(QString::fromUtf8(version)) >= FIRST_ALIGNED;
    const auto makeHeader = [&version, isAligned](quint64 size, quint32 packedListSize, quint32 listSize)
    {
        NByteBuilder header;
        header.AddBytes(QByteArrayLiteral("UnityFS\0"));
        header.AddBe(isAligned ? ALIGNED_FORMAT : OLD_FORMAT);
        header.AddBytes(QByteArrayLiteral("5.x.x\0"));
        header.AddBytes(version);
        header.AddU8(0);
        header.AddBe(size);
        header.AddBe(packedListSize);
        header.AddBe(listSize);
        header.AddBe(METHOD_LZ4 | HAS_ONE_LIST | IS_LIST_AT_END);
        header.Pad(isAligned ? ALIGNMENT : 1);
        const std::vector<quint8> bytes = header.GetBytes();
        return bytes;
    };
    out.Write(makeHeader(0, 0, 0));

    NPackLayout layout;
    for(const NPackItem& file : files)
    {
        layout.AddFile(file);
    }
    std::vector<NBlock> blocks;
    const auto pack = [level = job.level](std::span<const quint8> chunk)
    {
        std::vector<quint8> packed = NLz4Encoder::PackBlock(chunk, level);
        packed.resize(packed.size() < chunk.size() ? packed.size() : 0);
        return packed;
    };
    const auto use = [&blocks, &out](std::span<const quint8> chunk, std::vector<quint8>& packed)
    {
        const std::span<const quint8> data = packed.empty() ? chunk : std::span<const quint8>(packed);
        blocks.push_back({ static_cast<quint32>(chunk.size()), static_cast<quint32>(data.size()), !packed.empty() });
        out.Write(data);
    };
    const NSourcePtr source = layout.Open(input);
    NChunkPacker::Run(*source, BLOCK_SIZE, nullptr, pack, use);

    const NByteBuilder list = MakeList(blocks, files);
    const std::vector<quint8> packedList = NLz4Encoder::PackBlock(list.GetBytes(), job.level);
    out.Write(packedList);
    out.WriteAt(0, makeHeader(out.GetPos(), NPackField::Fit<quint32>(packedList.size()), NPackField::Fit<quint32>(list.GetBytes().size())));
}

}
