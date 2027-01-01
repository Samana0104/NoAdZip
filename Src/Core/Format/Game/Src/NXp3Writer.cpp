#include "NXp3Writer.h"

#include "NByteBuilder.h"
#include "NFilePacker.h"
#include "NPackField.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

struct NXp3Item
{
    NFilePacker::NPlace place;
    quint32 adler = 1;
};

void AddChunk(NByteBuilder& bytes, const QByteArray& kind, const NByteBuilder& content)
{
    bytes.AddBytes(kind);
    bytes.AddLe(static_cast<quint64>(content.GetBytes().size()));
    bytes.AddBytes(content.GetBytes());
}

void AddItem(NByteBuilder& list, const NPackItem& file, const NXp3Item& item)
{
    NByteBuilder info;
    info.AddLe(quint32{ 0 }); // flags
    info.AddLe(file.size);
    info.AddLe(item.place.size);
    info.AddLe(NPackField::Fit<quint16>(static_cast<quint64>(file.path.size())));
    for(const QChar letter : file.path)
    {
        info.AddLe(static_cast<quint16>(letter.unicode()));
    }
    info.AddLe(quint16{ 0 });

    NByteBuilder pieces;
    pieces.AddLe(quint32{ item.place.isPacked ? 1U : 0U });
    pieces.AddLe(item.place.offset);
    pieces.AddLe(file.size);
    pieces.AddLe(item.place.size);

    NByteBuilder sum;
    sum.AddLe(item.adler);

    NByteBuilder content;
    AddChunk(content, QByteArrayLiteral("info"), info);
    AddChunk(content, QByteArrayLiteral("segm"), pieces);
    AddChunk(content, QByteArrayLiteral("adlr"), sum);
    AddChunk(list, QByteArrayLiteral("File"), content);
}

}

QStringList NXp3Writer::GetSuffixes() const
{
    return { QStringLiteral("xp3") };
}

bool NXp3Writer::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NXp3Writer::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QByteArray magic = QByteArrayLiteral("XP3\r\n \n\x1A\x8B\x67\x01");
    out.Write(magic);
    out.Write(std::vector<quint8>(sizeof(quint64)));
    const QList<NPackItem> files = job.GetFiles();
    std::vector<NXp3Item> items(static_cast<size_t>(files.size()));
    NFilePacker packer(input, out);
    for(size_t index = 0; index < items.size(); index++)
    {
        NXp3Item& item = items[index];
        packer.Add(files.at(static_cast<qsizetype>(index)), { [level = job.level]
                                                              {
                                                                  NBlockEncoderPtr encoder = std::make_unique<NZlibEncoder>(level);
                                                                  return encoder;
                                                              },
                                                              {},
                                                              [&item](std::span<const quint8> data)
                                                              {
                                                                  item.adler = NZlibEncoder::UpdateAdler(item.adler, data);
                                                              },
                                                              [&item](const NFilePacker::NPlace& place)
                                                              {
                                                                  item.place = place;
                                                              } });
    }
    packer.Finish();

    NByteBuilder start;
    start.AddLe(out.GetPos());
    NByteBuilder list;
    for(size_t index = 0; index < items.size(); index++)
    {
        AddItem(list, files.at(static_cast<qsizetype>(index)), items[index]);
    }
    const std::vector<quint8> packed = NZlibEncoder::Pack(list.GetBytes(), job.level);
    NByteBuilder header;
    header.AddU8(1); // packed with zlib
    header.AddLe(static_cast<quint64>(packed.size()));
    header.AddLe(static_cast<quint64>(list.GetBytes().size()));
    out.Write(header.GetBytes());
    out.Write(packed);
    out.WriteAt(static_cast<quint64>(magic.size()), start.GetBytes());
}

}
