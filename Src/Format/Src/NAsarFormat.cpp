#include "NAsarFormat.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

#include "NChecksumSource.h"
#include "NFileSource.h"
#include "NPackedReader.h"

namespace NoAdZip
{

namespace
{

// The first Pickle contains the size of the second, which holds a padded JSON string.
constexpr quint64 HEADER_SIZE = 16;
constexpr quint64 MAX_JSON_SIZE = 32 * 1024 * 1024;

quint64 GetJsonSize(const QByteArray& data)
{
    if(data.size() < static_cast<qsizetype>(HEADER_SIZE) || qFromLittleEndian<quint32>(data.constData()) != 4)
    {
        return 0;
    }
    const quint64 size = qFromLittleEndian<quint32>(data.constData() + 12);
    const quint64 padded = (size + 3) & ~quint64{ 3 };
    if(qFromLittleEndian<quint32>(data.constData() + 4) != padded + 8 || qFromLittleEndian<quint32>(data.constData() + 8) != padded + 4)
    {
        return 0;
    }
    return size;
}

void AddFiles(const NFileReaderPtr& file, NPackedReader& reader, const QJsonObject& files, const QString& prefix, quint64 start, int depth)
{
    if(depth > 128 || prefix.size() > 4096)
    {
        ThrowDamaged();
    }
    for(auto it = files.begin(); it != files.end(); ++it)
    {
        const QString name = it.key();
        if(name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..") || name.contains('/') || name.contains('\\') || name.contains(QChar::Null))
        {
            ThrowDamaged();
        }
        const QJsonObject node = it.value().toObject();
        NArchiveEntry entry;
        entry.path = prefix + name;
        if(node.value("files").isObject())
        {
            entry.isDirectory = true;
            reader.AddEntry(entry);
            AddFiles(file, reader, node.value("files").toObject(), entry.path + QLatin1Char('/'), start, depth + 1);
            continue;
        }
        if(node.contains("link") || node.value("unpacked").toBool())
        {
            // Do not follow references to files outside the archive.
            reader.SetListError(NArchiveError(NArchiveErrorKind::UNSUPPORTED, QStringLiteral("ASAR link/unpacked")));
            continue;
        }

        bool ok = false;
        const quint64 offset = node.value("offset").toString().toULongLong(&ok);
        entry.size = node.value("size").toInteger(-1);
        entry.isExecutable = node.value("executable").toBool();
        const quint64 size = static_cast<quint64>(entry.size);
        if(!ok || entry.size < 0 || offset > file->GetSize() - start || size > file->GetSize() - start - offset)
        {
            ThrowDamaged();
        }

        QByteArray hash;
        if(node.contains("integrity"))
        {
            const QJsonObject info = node.value("integrity").toObject();
            if(info.value("algorithm").toString() != QStringLiteral("SHA256"))
            {
                ThrowUnsupported(QStringLiteral("ASAR integrity"));
            }
            const QByteArray hex = info.value("hash").toString().toLatin1();
            hash = QByteArray::fromHex(hex);
            if(hex.size() != 64 || hash.size() != 32 || (!size && hash != QCryptographicHash::hash(QByteArray(), QCryptographicHash::Sha256)))
            {
                ThrowDamaged();
            }
        }
        reader.AddFile(std::move(entry), size, std::nullopt, [file, pos = start + offset, size, hash]
                       {
                           NSourcePtr data = std::make_unique<NFileSource>(file, pos, size);
                           if(!hash.isEmpty())
                           {
                               data = std::make_unique<NChecksumSource>(std::move(data), size, std::make_unique<NHashChecksum>(QCryptographicHash::Sha256, hash));
                           }
                           return data;
                       });
    }
}

}

QStringList NAsarFormat::GetSuffixes() const
{
    return { QStringLiteral("asar") };
}

bool NAsarFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, HEADER_SIZE + 1);
    const bool match = GetJsonSize(head) > 0 && head.endsWith('{');
    return match;
}

NArchiveReaderPtr NAsarFormat::Open(const NFileReaderPtr& file) const
{
    const quint64 size = GetJsonSize(file->ReadBlock(0, HEADER_SIZE));
    const quint64 start = HEADER_SIZE + ((size + 3) & ~quint64{ 3 });
    if(size > MAX_JSON_SIZE || start > file->GetSize())
    {
        ThrowDamaged();
    }
    const QJsonDocument header = QJsonDocument::fromJson(file->ReadBlock(HEADER_SIZE, size));
    const QJsonValue files = header.object().value("files");
    if(!files.isObject())
    {
        ThrowDamaged();
    }
    auto reader = std::make_unique<NPackedReader>();
    AddFiles(file, *reader, files.toObject(), {}, start, 0);
    return reader;
}

}
