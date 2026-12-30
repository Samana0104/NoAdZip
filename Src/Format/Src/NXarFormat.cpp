#include "NXarFormat.h"

#include <QHash>
#include <QXmlStreamReader>

#include "NByteParser.h"
#include "NBzip2Decoder.h"
#include "NChecksumSource.h"
#include "NFileSource.h"
#include "NInflateDecoder.h"
#include "NPackedReader.h"
#include "NStreamPacker.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MIN_HEADER_SIZE = 28;
constexpr quint64 MAX_TABLE_SIZE = 256ULL * 1024 * 1024;
constexpr int MAX_DEPTH = 256;
constexpr quint64 ZLIB_HEADER_SIZE = 2;

struct NXarItem
{
    QString name;
    QString type;
    QString hardLinkId;
    QString linkTarget;
    QDateTime modified;
    quint32 mode = 0;
    bool hasData = false;
    quint64 offset = 0;
    quint64 packedSize = 0;
    quint64 size = 0;
    QString encoding;
    QString checksumKind;
    QByteArray checksum;
};

NSourcePtr OpenZlib(NSourcePtr packed)
{
    const NInputPtr input = MakeInput(std::move(packed));
    input->Skip(ZLIB_HEADER_SIZE);
    NSourcePtr source = std::make_unique<NInflateDecoder>(input);
    return source;
}

NSourcePtr OpenItem(const NFileReaderPtr& file, const NXarItem& item)
{
    NSourcePtr source = std::make_unique<NFileSource>(file, item.offset, item.packedSize);
    if(item.encoding == QLatin1StringView("application/x-gzip"))
    {
        source = OpenZlib(std::move(source));
    }
    else if(item.encoding == QLatin1StringView("application/x-bzip2"))
    {
        source = std::make_unique<NBzip2Decoder>(MakeInput(std::move(source)));
    }
    else if(item.encoding == QLatin1StringView("application/x-lzma") || item.encoding == QLatin1StringView("application/x-xz"))
    {
        const NPackerKind kind = NStreamPacker::Detect(file->Peek(item.offset, NStreamPacker::MAGIC_SIZE));
        source = NStreamPacker::Open(kind == NPackerKind::NONE ? NPackerKind::LZMA : kind, std::move(source));
    }
    else if(!item.encoding.isEmpty() && item.encoding != QLatin1StringView("application/octet-stream"))
    {
        ThrowUnsupported(item.encoding);
    }

    std::optional<QCryptographicHash::Algorithm> algorithm;
    const QString kind = item.checksumKind.toLower();
    if(kind == QLatin1StringView("sha1"))
    {
        algorithm = QCryptographicHash::Sha1;
    }
    else if(kind == QLatin1StringView("md5"))
    {
        algorithm = QCryptographicHash::Md5;
    }
    else if(kind == QLatin1StringView("sha256"))
    {
        algorithm = QCryptographicHash::Sha256;
    }
    else if(kind == QLatin1StringView("sha512"))
    {
        algorithm = QCryptographicHash::Sha512;
    }
    if(algorithm && !item.checksum.isEmpty())
    {
        source = std::make_unique<NChecksumSource>(std::move(source), item.size, std::make_unique<NHashChecksum>(*algorithm, item.checksum));
    }
    return source;
}

quint64 ReadNumber(QXmlStreamReader& xml)
{
    bool isOk = false;
    const quint64 value = xml.readElementText().trimmed().toULongLong(&isOk);
    if(!isOk)
    {
        ThrowDamaged();
    }
    return value;
}

void ReadData(QXmlStreamReader& xml, NXarItem& item, quint64 heapStart)
{
    item.hasData = true;
    while(xml.readNextStartElement())
    {
        if(xml.name() == QLatin1StringView("offset"))
        {
            item.offset = heapStart + ReadNumber(xml);
        }
        else if(xml.name() == QLatin1StringView("length"))
        {
            item.packedSize = ReadNumber(xml);
        }
        else if(xml.name() == QLatin1StringView("size"))
        {
            item.size = ReadNumber(xml);
        }
        else if(xml.name() == QLatin1StringView("encoding"))
        {
            item.encoding = xml.attributes().value(QLatin1StringView("style")).toString();
            xml.skipCurrentElement();
        }
        else if(xml.name() == QLatin1StringView("extracted-checksum"))
        {
            item.checksumKind = xml.attributes().value(QLatin1StringView("style")).toString();
            item.checksum = QByteArray::fromHex(xml.readElementText().toLatin1());
        }
        else
        {
            xml.skipCurrentElement();
        }
    }
}

// Reads the <file> elements, which are nested like the folders.
class NXarTableReader final
{
public:
    NXarTableReader(NFileReaderPtr file, const QByteArray& table, quint64 heapStart)
        : file(std::move(file))
        , xml(table)
        , heapStart(heapStart)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        while(!this->xml.atEnd())
        {
            this->xml.readNext();
            if(this->xml.isStartElement() && this->xml.name() == QLatin1StringView("file"))
            {
                ReadFile(QString(), 0);
            }
        }
        if(this->xml.hasError())
        {
            ThrowDamaged();
        }
        ResolveHardLinks();
        return std::move(this->reader);
    }

private:
    void ReadFile(const QString& parentPath, int depth)
    {
        if(depth > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        NXarItem item;
        const QString id = this->xml.attributes().value(QLatin1StringView("id")).toString();
        QString path;
        bool isAdded = false;
        // Child files come after the properties of their folder, but do not rely on it.
        const auto addOnce = [&]
        {
            if(!isAdded)
            {
                path = parentPath + item.name;
                this->indexes.insert(id, this->reader->GetEntries().size());
                AddItem(item, path);
                isAdded = true;
            }
        };
        while(this->xml.readNextStartElement())
        {
            const QStringView name = this->xml.name();
            if(name == QLatin1StringView("file"))
            {
                addOnce();
                ReadFile(path + QLatin1Char('/'), depth + 1);
            }
            else if(name == QLatin1StringView("name"))
            {
                const bool isBase64 = this->xml.attributes().value(QLatin1StringView("enctype")) == QLatin1StringView("base64");
                const QString text = this->xml.readElementText();
                item.name = isBase64 ? QString::fromUtf8(QByteArray::fromBase64(text.toLatin1())) : text;
            }
            else if(name == QLatin1StringView("type"))
            {
                item.hardLinkId = this->xml.attributes().value(QLatin1StringView("link")).toString();
                item.type = this->xml.readElementText().trimmed();
            }
            else if(name == QLatin1StringView("link"))
            {
                item.linkTarget = this->xml.readElementText();
            }
            else if(name == QLatin1StringView("mode"))
            {
                item.mode = this->xml.readElementText().trimmed().toUInt(nullptr, 8);
            }
            else if(name == QLatin1StringView("mtime"))
            {
                item.modified = QDateTime::fromString(this->xml.readElementText().trimmed(), Qt::ISODate).toLocalTime();
            }
            else if(name == QLatin1StringView("data"))
            {
                ReadData(this->xml, item, this->heapStart);
            }
            else
            {
                this->xml.skipCurrentElement();
            }
        }
        addOnce();
    }

    void AddItem(const NXarItem& item, const QString& path)
    {
        NArchiveEntry entry;
        entry.path = path;
        entry.modified = item.modified;
        entry.isDirectory = item.type == QLatin1StringView("directory");
        if(item.type == QLatin1StringView("hardlink") && item.hardLinkId != QLatin1StringView("original"))
        {
            this->hardLinks.push_back({ this->reader->GetEntries().size(), item.hardLinkId });
        }
        const bool isLink = item.type == QLatin1StringView("symlink");
        if(isLink)
        {
            entry.linkTarget = item.linkTarget;
        }
        if(entry.isDirectory || isLink || !item.hasData)
        {
            this->reader->AddEntry(std::move(entry));
            return;
        }
        entry.size = static_cast<qint64>(item.size);
        entry.isExecutable = NUnixMode(item.mode & 0777).IsExecutable();
        this->reader->AddFile(std::move(entry), item.size, std::nullopt, [file = this->file, item]
                              {
                                  NSourcePtr source = OpenItem(file, item);
                                  return source;
                              });
    }

    void ResolveHardLinks()
    {
        for(const auto& [entry, id] : this->hardLinks)
        {
            const qsizetype target = this->indexes.value(id, -1);
            if(target >= 0 && target != entry)
            {
                this->reader->MakeHardLink(entry, target);
            }
        }
    }

    NFileReaderPtr file;
    QXmlStreamReader xml;
    quint64 heapStart;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    QHash<QString, qsizetype> indexes; // entry for each id
    std::vector<std::pair<qsizetype, QString>> hardLinks;
};

}

QStringList NXarFormat::GetSuffixes() const
{
    return { QStringLiteral("xar"), QStringLiteral("pkg"), QStringLiteral("xip") };
}

bool NXarFormat::IsMatch(const NFileReader& file) const
{
    return file.Peek(0, sizeof(quint32)) == "xar!";
}

NArchiveReaderPtr NXarFormat::Open(const NFileReaderPtr& file) const
{
    NByteParser parser(file->ReadBlock(0, MIN_HEADER_SIZE));
    parser.Skip(sizeof(quint32));
    const quint64 headerSize = parser.ReadBe16();
    parser.Skip(sizeof(quint16));
    const quint64 packedSize = parser.ReadBe64();
    const quint64 size = parser.ReadBe64();
    if(size > MAX_TABLE_SIZE || packedSize > file->GetSize())
    {
        ThrowDamaged();
    }
    const NInputPtr input = MakeInput(OpenZlib(std::make_unique<NFileSource>(file, headerSize, packedSize)));
    const QByteArray table = input->ReadBytes(static_cast<size_t>(size));
    NArchiveReaderPtr reader = NXarTableReader(file, table, headerSize + packedSize).Read();
    return reader;
}

}
