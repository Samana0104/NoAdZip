#include "NXarWriter.h"

#include <QCryptographicHash>
#include <QXmlStreamWriter>

#include "NByteBuilder.h"
#include "NHashSink.h"
#include "NHashSource.h"
#include "NPackTree.h"
#include "NParallelEncoder.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint16 HEADER_SIZE = 28;
constexpr qsizetype HASH_SIZE = 20;
constexpr quint64 STORED_BLOCK_SIZE = 65535;

struct NXarData
{
    quint64 offset = 0; // from the start of the heap
    quint64 packedSize = 0;
    QByteArray hash = QByteArray(HASH_SIZE, '\0');
    QByteArray packedHash = hash;
};

void WriteFiles(QXmlStreamWriter& xml, const NPackNode& folder, const std::vector<NXarData>& data)
{
    for(const NPackNode* node : folder.children)
    {
        const NPackItem& item = *node->item;
        xml.writeStartElement(QStringLiteral("file"));
        xml.writeAttribute(QStringLiteral("id"), QString::number(node->index));
        xml.writeTextElement(QStringLiteral("name"), node->name);
        xml.writeTextElement(QStringLiteral("type"), item.IsLink() ? QStringLiteral("symlink") : item.isDirectory ? QStringLiteral("directory")
                                                                                                                  : QStringLiteral("file"));
        if(item.IsLink())
        {
            xml.writeStartElement(QStringLiteral("link"));
            xml.writeAttribute(QStringLiteral("type"), QStringLiteral("broken")); // It is not known what it points to.
            xml.writeCharacters(item.linkTarget);
            xml.writeEndElement();
        }
        xml.writeTextElement(QStringLiteral("mode"), item.isDirectory || item.isExecutable ? QStringLiteral("0755") : QStringLiteral("0644"));
        xml.writeTextElement(QStringLiteral("uid"), QStringLiteral("0"));
        xml.writeTextElement(QStringLiteral("gid"), QStringLiteral("0"));
        xml.writeTextElement(QStringLiteral("user"), QStringLiteral("root"));
        xml.writeTextElement(QStringLiteral("group"), QStringLiteral("wheel"));
        if(item.modified.isValid())
        {
            xml.writeTextElement(QStringLiteral("mtime"), item.modified.toUTC().toString(Qt::ISODate));
        }
        if(!item.isDirectory && !item.IsLink() && item.size > 0)
        {
            const NXarData& packed = data[node->index];
            const auto writeHash = [&xml](const QString& name, const QByteArray& hash)
            {
                xml.writeStartElement(name);
                xml.writeAttribute(QStringLiteral("style"), QStringLiteral("sha1"));
                xml.writeCharacters(QString::fromLatin1(hash.toHex()));
                xml.writeEndElement();
            };
            xml.writeStartElement(QStringLiteral("data"));
            xml.writeTextElement(QStringLiteral("length"), QString::number(packed.packedSize));
            xml.writeTextElement(QStringLiteral("offset"), QString::number(packed.offset));
            xml.writeTextElement(QStringLiteral("size"), QString::number(item.size));
            xml.writeEmptyElement(QStringLiteral("encoding"));
            xml.writeAttribute(QStringLiteral("style"), QStringLiteral("application/x-gzip")); // The data is zlib in truth.
            writeHash(QStringLiteral("extracted-checksum"), packed.hash);
            writeHash(QStringLiteral("archived-checksum"), packed.packedHash);
            xml.writeEndElement();
        }
        WriteFiles(xml, *node, data);
        xml.writeEndElement();
    }
}

QByteArray MakeTable(const NPackTree& tree, const std::vector<NXarData>& data)
{
    QByteArray table;
    QXmlStreamWriter xml(&table);
    xml.writeStartDocument();
    xml.writeStartElement(QStringLiteral("xar"));
    xml.writeStartElement(QStringLiteral("toc"));
    xml.writeTextElement(QStringLiteral("creation-time"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    xml.writeStartElement(QStringLiteral("checksum")); // of the table. It comes first in the heap.
    xml.writeAttribute(QStringLiteral("style"), QStringLiteral("sha1"));
    xml.writeTextElement(QStringLiteral("offset"), QStringLiteral("0"));
    xml.writeTextElement(QStringLiteral("size"), QString::number(HASH_SIZE));
    xml.writeEndElement();
    WriteFiles(xml, tree.GetRoot(), data);
    xml.writeEndDocument();
    return table;
}

// zlib data without compression, so that the size is known before the content
QByteArray StoreTable(const QByteArray& table)
{
    constexpr quint16 ZLIB_HEADER = 0x7801;
    NByteBuilder stored;
    stored.AddBe(ZLIB_HEADER);
    qsizetype start = 0;
    do
    {
        const qsizetype size = std::min(table.size() - start, static_cast<qsizetype>(STORED_BLOCK_SIZE));
        stored.AddU8(start + size == table.size() ? 1 : 0);
        stored.AddLe(static_cast<quint16>(size));
        stored.AddLe(static_cast<quint16>(~size));
        stored.AddBytes(table.sliced(start, size));
        start += size;
    } while(start < table.size());
    stored.AddBe(NZlibEncoder::UpdateAdler(1, std::span(reinterpret_cast<const quint8*>(table.constData()), static_cast<size_t>(table.size()))));
    const std::vector<quint8>& bytes = stored.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

}

QStringList NXarWriter::GetSuffixes() const
{
    return { QStringLiteral("xar"), QStringLiteral("pkg") };
}

bool NXarWriter::IsFolderRoot(const QString& suffix) const
{
    return suffix == QLatin1StringView("pkg");
}

void NXarWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    // The table comes first, but the packed sizes are known last. So there is space for the longest numbers, and spaces fill the rest.
    const NPackTree tree(job.items);
    std::vector<NXarData> data(tree.GetNodes().size());
    for(NXarData& item : data)
    {
        item.offset = std::numeric_limits<quint64>::max();
        item.packedSize = item.offset;
    }
    const qsizetype tableSize = MakeTable(tree, data).size();
    const QByteArray space = StoreTable(QByteArray(tableSize, ' '));
    const quint64 heapStart = HEADER_SIZE + static_cast<quint64>(space.size());
    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("xar!"));
    header.AddBe(HEADER_SIZE);
    header.AddBe(quint16{ 1 });
    header.AddBe(static_cast<quint64>(space.size()));
    header.AddBe(static_cast<quint64>(tableSize));
    header.AddBe(quint32{ 1 }); // SHA-1
    out.Write(header.GetBytes());
    out.Write(space);
    out.Write(QByteArray(HASH_SIZE, '\0'));

    struct NChain
    {
        NChain(NByteSink& sink, NPackLevel level)
            : hash(QCryptographicHash::Sha1)
            , sink(sink, QCryptographicHash::Sha1)
            , encoder(level)
        {
        }

        QCryptographicHash hash;
        NHashSink sink;
        NZlibEncoder encoder;
    };
    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    for(const std::unique_ptr<NPackNode>& node : tree.GetNodes())
    {
        if(node->IsDirectory() || node->item->IsLink() || node->item->size == 0)
        {
            continue;
        }
        const auto chain = std::make_shared<NChain>(out, job.level);
        chain->encoder.SetMonitor(input.GetMonitor());
        NXarData& item = data[node->index];
        pool.AddStep([&item, &out, heapStart]
                     {
                         item.offset = out.GetPos() - heapStart;
                     });
        NHashSource source(input.Open(*node->item), chain->hash);
        NParallelEncoder::Add(source, chain->encoder, chain->sink, pool);
        item.hash = chain->hash.result();
        pool.AddStep([chain, &item, &out, heapStart]
                     {
                         item.packedSize = out.GetPos() - heapStart - item.offset;
                         item.packedHash = chain->sink.GetHash();
                     });
    }
    pool.Finish();

    const QByteArray table = StoreTable(MakeTable(tree, data).leftJustified(tableSize, ' '));
    const QByteArray end = table + QCryptographicHash::hash(table, QCryptographicHash::Sha1);
    out.WriteAt(HEADER_SIZE, std::span(reinterpret_cast<const quint8*>(end.constData()), static_cast<size_t>(end.size())));
}

}
