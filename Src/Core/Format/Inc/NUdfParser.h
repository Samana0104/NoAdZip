#pragma once

#include <QHash>
#include <QSet>

#include "NByteParser.h"
#include "NFileSource.h"
#include "NPackedReader.h"
#include "NRunSource.h"

namespace NoAdZip
{

// Reads the directories of a UDF disc image, as on DVDs and on the setup discs of Windows.
class NUdfParser final
{
public:
    explicit NUdfParser(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    struct NAddress
    {
        quint32 block = 0;
        quint16 partition = 0;
    };
    struct NPartition
    {
        quint16 number = 0;
        quint64 start = 0; // byte offset in the file
        // The blocks are in other places, one extent after another.
        bool isMapped = false;
        std::vector<NExtent> extents;
        std::vector<quint64> starts; // of each extent in the partition
        // Some packets were replaced: their number, and the byte offset of the new one.
        quint64 packetSize = 0;
        QHash<quint64, quint64> packets;
    };
    struct NAnchor
    {
        quint64 sectorSize = 0;
        quint64 sector = 0;
    };
    struct NNode
    {
        quint8 kind = 0;
        quint64 size = 0;
        QDateTime modified;
        bool isExecutable = false;
        std::vector<NDataRun> pieces;
    };

    [[nodiscard]] static std::optional<NAnchor> FindAnchor(const NFileReader& file);
    // Reads a descriptor block and checks its tag. Returns an empty array if it has another kind.
    [[nodiscard]] QByteArray ReadDescriptor(quint64 offset, quint16 kind) const;
    [[nodiscard]] static NAddress ReadAddress(NByteParser& parser);
    [[nodiscard]] static QDateTime ReadTime(NByteParser& parser);
    [[nodiscard]] static QString ReadName(const QByteArray& data);

    void ReadVolume();
    void ReadPartitionMaps(const QByteArray& descriptor);
    [[nodiscard]] quint16 FindBase(quint16 number) const;
    void ReadSpareBlocks(NByteParser& map, NPartition& partition) const;
    void ReadVirtualBlocks(quint16 base, NPartition& partition) const;
    [[nodiscard]] NExtent GetPlace(const NAddress& address) const;
    [[nodiscard]] NNode ReadNode(quint64 offset, quint16 partition) const;
    [[nodiscard]] NNode ReadNode(const NAddress& address) const;
    void ReadPieces(const QByteArray& area, bool isLong, quint16 partition, NNode& node) const;
    [[nodiscard]] QByteArray ReadAll(const NNode& node) const;
    void ReadDirectory(const NAddress& address, const NNode& node, const QString& path, int depth);
    void AddNode(const NAddress& address, const QString& path, int depth);

    NFileReaderPtr file;
    quint64 sectorSize = 0;
    std::unique_ptr<NPackedReader> reader;
    std::vector<NPartition> physical;   // by the number in the partition descriptor
    std::vector<NPartition> partitions; // as addresses refer to them
    NAddress root;
    QSet<quint64> visited; // directories, to find loops
};

}
