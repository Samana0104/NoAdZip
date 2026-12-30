#pragma once

#include <QHash>
#include <QSet>

#include "NByteParser.h"
#include "NPackedReader.h"
#include "NWimResource.h"

namespace NoAdZip
{

// Reads the directories of the images in a WIM file.
class NWimParser final
{
public:
    explicit NWimParser(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    struct NDirectoryItem
    {
        quint32 attributes = 0;
        quint64 childOffset = 0;
        quint64 modified = 0;
        quint32 reparseTag = 0;
        quint64 linkGroup = 0;
        QByteArray hash; // of the data
        QString name;
    };

    // Opens the other files of a split image.
    void AddParts(quint16 partCount);
    void ReadHeader(quint64 partStart);
    void ReadResources(quint64 partStart);
    void ReadImage(const NWimResource& metadata, const QString& prefix);
    void ReadDirectory(const QByteArray& data, quint64 offset, const QString& path, int depth);
    [[nodiscard]] static std::optional<NDirectoryItem> ReadItem(NByteParser& parser);
    void AddSolidFiles();
    void AddItem(const NDirectoryItem& item, const QString& path);
    [[nodiscard]] QString ReadLinkTarget(const NWimResource& resource, quint32 tag);
    // Reads a small file from a solid group.
    [[nodiscard]] QByteArray ReadSolid(const NWimResource& resource);

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader;
    NWimPacking packing;
    NWimResource resourceTable;
    std::vector<NWimResource> images;
    QHash<QByteArray, NWimResource> resources; // by the SHA-1 of their data
    struct NSolidFile
    {
        NArchiveEntry entry;
        NWimResource resource;
        QByteArray hash;
    };

    std::vector<std::shared_ptr<NWimSolid>> solids;
    std::vector<quint8> solidChunk;            // the last one that ReadSolid unpacked
    std::pair<size_t, size_t> solidChunkIndex; // its group and number
    std::vector<NSolidFile> solidFiles;        // they are added in the order of their data
    QSet<quint64> visited;                     // directories of the current image, to find loops
    QHash<quint64, qsizetype> linkGroups;      // first entry of each group of hard links in the current image
};

}
