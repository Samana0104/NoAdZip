#pragma once

#include <QSet>

#include "NByteParser.h"
#include "NFileSource.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Reads the directories of an ISO 9660 disc image, with the long names of Joliet or Rock Ridge if there are any.
class NIsoParser final
{
public:
    static constexpr quint64 SECTOR_SIZE = 2048;
    static constexpr quint64 FIRST_DESCRIPTOR = 16; // sector

    // wholeSectors: the same disc with all 2352 bytes of each sector, if they are known. Movies and sound on the discs of
    // consoles use the space of the error correction, so that the usual 2048 bytes are not enough.
    explicit NIsoParser(NFileReaderPtr file, NFileReaderPtr wholeSectors = nullptr);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    struct NRecord
    {
        quint64 block = 0;
        quint64 size = 0;
        QDateTime modified;
        quint8 flags = 0;
        QByteArray name;
        QByteArray systemUse; // where Rock Ridge keeps its fields
    };
    // What Rock Ridge knows about an entry
    struct NRockRidge
    {
        QByteArray name;
        QByteArray linkTarget;
        QDateTime modified;
        std::optional<quint32> mode;
        std::optional<quint64> childBlock; // the directory was moved there
        bool isMoved = false;
        std::optional<quint64> realSize; // of a file that is packed with zisofs
    };

    void ReadDescriptors();
    [[nodiscard]] static std::optional<NRecord> ReadRecord(NByteParser& parser);
    void DetectRockRidge();
    void ReadDirectory(const NRecord& directory, const QString& path, int depth);
    void AddRecord(const NRecord& record, std::vector<NExtent>& extents, quint64 totalSize, const QString& parentPath, int depth);
    [[nodiscard]] NRockRidge ReadRockRidge(const NRecord& record) const;
    void ReadSystemUse(const QByteArray& area, NRockRidge& result, std::optional<NExtent>& next, bool& isLinkOpen) const;
    [[nodiscard]] QString GetName(const NRecord& record) const;
    [[nodiscard]] quint64 GetDirectorySize(quint64 block) const;

    NFileReaderPtr file;
    NFileReaderPtr wholeSectors;
    std::unique_ptr<NPackedReader> reader;
    quint64 blockSize = SECTOR_SIZE;
    NRecord root;
    NRecord jolietRoot;
    bool hasJoliet = false;
    bool isJoliet = false;
    bool hasRockRidge = false;
    quint64 skippedBytes = 0; // at the start of each system use area
    QSet<quint64> visited;    // blocks of the directories, to find loops
};

}
