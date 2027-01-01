#pragma once

#include <QHash>

#include "NFileReader.h"
#include "NVolume.h"

namespace NoAdZip
{

// JFFS2, which writes every change as a new node in flash memory. There is no table, so this reads all nodes.
class NJffs2Volume final : public NVolume
{
public:
    explicit NJffs2Volume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

private:
    struct NDataNode
    {
        quint32 version = 0;
        quint32 mode = 0;
        quint32 fileSize = 0;
        quint32 seconds = 0;
        quint32 position = 0; // in the file
        quint32 packedSize = 0;
        quint32 size = 0;
        quint32 checksum = 0;
        quint64 offset = 0; // in the image
        quint8 method = 0;
    };
    struct NNameNode
    {
        quint32 version = 0;
        quint32 id = 0; // 0 if the name was deleted
        QByteArray name;
    };

    void Scan();
    void AddNode(const QByteArray& node, quint16 type, quint64 offset);
    [[nodiscard]] quint16 Read16(const QByteArray& data, qsizetype position) const;
    [[nodiscard]] quint32 Read32(const QByteArray& data, qsizetype position) const;
    [[nodiscard]] std::vector<quint8> Unpack(const NDataNode& node, size_t start, size_t size) const;

    NFileReaderPtr file;
    bool isBigEndian = false;
    QHash<quint32, std::vector<NDataNode>> inodes; // sorted by version
    QHash<quint32, std::vector<NNameNode>> names;  // by directory
    QHash<quint32, quint32> linkCounts;
};

}
