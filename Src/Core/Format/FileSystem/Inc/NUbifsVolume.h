#pragma once

#include <QHash>

#include "NFileReader.h"
#include "NVolume.h"

namespace NoAdZip
{

// UBIFS, a file system for flash memory with an index. What came after the last commit is in a journal.
class NUbifsVolume final : public NVolume
{
public:
    explicit NUbifsVolume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

private:
    struct NPlace
    {
        quint32 block = 0; // an erase block
        quint32 offset = 0;
        quint32 size = 0;
    };
    struct NItem
    {
        quint64 key = 0;
        NPlace place;
    };
    struct NNode
    {
        quint8 type = 0;
        quint64 number = 0; // nodes that are written later have larger numbers
        NPlace place;
        QByteArray data;
    };
    struct NNewName
    {
        quint32 id = 0; // 0 if the name was deleted
        QByteArray name;
    };

    [[nodiscard]] quint64 GetOffset(const NPlace& place) const;
    // Throws DAMAGED if there is no good node. type: nullopt for any
    [[nodiscard]] QByteArray ReadNodeAt(const NPlace& place, std::optional<quint8> type) const;
    // Reads the nodes of an erase block up to the first empty place.
    [[nodiscard]] std::vector<NNode> ScanBlock(quint32 block, quint32 offset) const;
    void ReadIndex(const NPlace& place, int level, int depth);
    void ReplayJournal(quint32 logBlock, quint32 logBlocks);
    void ApplyNode(const NNode& node);
    [[nodiscard]] std::span<const NItem> FindItems(quint64 first, quint64 last) const;
    [[nodiscard]] QByteArray ReadInode(quint64 id) const;

    NFileReaderPtr file;
    quint64 blockSize = 0; // of an erase block
    quint64 blockCount = 0;
    std::vector<NItem> items; // sorted by key
    // Only used while the journal is read
    std::map<quint64, NPlace> newItems;
    std::vector<std::pair<quint64, quint64>> deleted; // ranges of keys
    QHash<quint32, std::vector<NNewName>> newNames;   // by directory, the oldest first
};

}
