#include "NAsarWriter.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NPackTree.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype HASH_SIZE = 32;
constexpr quint64 BLOCK_SIZE = 4 * 1024 * 1024; // each has a hash of its own

struct NAsarHashes
{
    QByteArray whole;
    std::vector<QByteArray> blocks;
};

// Takes the data of a file, and hashes the whole and each block.
class NAsarSink final : public NByteSink
{
public:
    explicit NAsarSink(NByteSink& sink)
        : sink(sink)
    {
    }

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override
    {
        this->sink.Write(data, size);
        this->whole.addData(QByteArrayView(data, static_cast<qsizetype>(size)));
        while(size > 0)
        {
            const size_t count = std::min(size, static_cast<size_t>(BLOCK_SIZE - this->blockPos));
            this->block.addData(QByteArrayView(data, static_cast<qsizetype>(count)));
            this->blockPos += count;
            data += count;
            size -= count;
            if(this->blockPos == BLOCK_SIZE)
            {
                EndBlock();
            }
        }
    }

    [[nodiscard]] NAsarHashes Finish()
    {
        if(this->blockPos > 0 || this->blocks.empty())
        {
            EndBlock();
        }
        return { this->whole.result(), this->blocks };
    }

private:
    void EndBlock()
    {
        this->blocks.push_back(this->block.result());
        this->block.reset();
        this->blockPos = 0;
    }

    NByteSink& sink;
    QCryptographicHash whole{ QCryptographicHash::Sha256 };
    QCryptographicHash block{ QCryptographicHash::Sha256 };
    quint64 blockPos = 0;
    std::vector<QByteArray> blocks;
};

QJsonObject MakeFolder(const NPackNode& folder, const std::vector<quint64>& offsets, const std::vector<NAsarHashes>& hashes)
{
    QJsonObject files;
    for(const NPackNode* node : folder.children)
    {
        if(node->IsDirectory())
        {
            files.insert(node->name, MakeFolder(*node, offsets, hashes));
            continue;
        }
        const NAsarHashes& hash = hashes[node->index];
        QJsonArray blocks;
        for(const QByteArray& block : hash.blocks)
        {
            blocks.append(QString::fromLatin1(block.toHex()));
        }
        QJsonObject file{
            { QStringLiteral("size"), static_cast<qint64>(node->item->size) },
            { QStringLiteral("offset"), QString::number(offsets[node->index]) },
            { QStringLiteral("integrity"), QJsonObject{ { QStringLiteral("algorithm"), QStringLiteral("SHA256") }, { QStringLiteral("hash"), QString::fromLatin1(hash.whole.toHex()) }, { QStringLiteral("blockSize"), static_cast<qint64>(BLOCK_SIZE) }, { QStringLiteral("blocks"), blocks } } }
        };
        if(node->item->isExecutable)
        {
            file.insert(QStringLiteral("executable"), true);
        }
        files.insert(node->name, file);
    }
    return { { QStringLiteral("files"), files } };
}

}

QStringList NAsarWriter::GetSuffixes() const
{
    return { QStringLiteral("asar") };
}

bool NAsarWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NAsarWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    // The hashes are known last, but they always have the same length.
    const NPackTree tree(job.items);
    std::vector<quint64> offsets(tree.GetNodes().size());
    std::vector<NAsarHashes> hashes(offsets.size());
    quint64 offset = 0;
    for(const std::unique_ptr<NPackNode>& node : tree.GetNodes())
    {
        if(node->item && node->item->IsLink())
        {
            ThrowUnsupported(QStringLiteral("ASAR: ") + node->item->path);
        }
        if(!node->IsDirectory())
        {
            const QByteArray noHash(HASH_SIZE, '\0');
            offsets[node->index] = offset;
            hashes[node->index] = { noHash, std::vector<QByteArray>(static_cast<size_t>(std::max<quint64>((node->item->size + BLOCK_SIZE - 1) / BLOCK_SIZE, 1)), noHash) };
            offset += node->item->size;
        }
    }
    const auto makeHeader = [&]
    {
        constexpr quint32 ALIGNMENT = 4;
        const QByteArray json = QJsonDocument(MakeFolder(tree.GetRoot(), offsets, hashes)).toJson(QJsonDocument::Compact);
        const quint32 size = static_cast<quint32>(json.size());
        const quint32 paddedSize = (size + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
        NByteBuilder header;
        header.AddLe(quint32{ 4 });
        header.AddLe(paddedSize + 8);
        header.AddLe(paddedSize + 4);
        header.AddLe(size);
        header.AddBytes(json);
        header.Pad(ALIGNMENT);
        return header.GetBytes();
    };
    out.Write(makeHeader());
    for(const std::unique_ptr<NPackNode>& node : tree.GetNodes())
    {
        if(!node->IsDirectory())
        {
            NAsarSink sink(out);
            input.Copy(*node->item, sink);
            hashes[node->index] = sink.Finish();
        }
    }
    out.WriteAt(0, makeHeader());
}

}
