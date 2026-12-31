#pragma once

#include "NByteParser.h"
#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// What the packs of many games have in common: a list of names, offsets, and sizes.
class NGamePack final
{
public:
    static constexpr quint32 MAX_FILES = 10'000'000;

    NGamePack() = delete;

    // Reads a list that is larger than the file allows as damaged. itemSize: the smallest size of one item
    static void CheckCount(quint64 count, quint64 itemSize, quint64 available);
    // Uses '/' and removes what does not belong to the path, such as slashes and drives at the start. Never returns an empty path.
    [[nodiscard]] static QString CleanPath(const QByteArray& name);
    [[nodiscard]] static QString CleanPath(QString name);
    // Reads a name in a field of a fixed size, which ends at the first zero byte.
    [[nodiscard]] static QByteArray ReadName(NByteParser& parser, quint64 size);
    // Adds a file that is stored without packing. Throws DAMAGED if it lies outside of the pack.
    static void AddStored(NPackedReader& reader, const NFileReaderPtr& file, const QString& path, const NExtent& data, std::optional<quint32> crc = std::nullopt);
    // Adds a file that is made in memory, such as a description.
    static void AddText(NPackedReader& reader, const QString& path, const QByteArray& data);
    // Adds a file that is made when it is needed. size: UNKNOWN_SIZE if it is not known before
    static void AddMade(NPackedReader& reader, const QString& path, qint64 size, std::function<QByteArray()> make);
    // Unpacks a zlib stream with its header.
    [[nodiscard]] static NSourcePtr OpenZlib(NSourcePtr source);
    // Reads everything. Throws TOO_LARGE above maxSize.
    [[nodiscard]] static QByteArray ReadAll(NByteSource& source, quint64 maxSize);
    // Opens a file next to the pack. name: only its last part counts, so that a pack cannot point to another folder
    [[nodiscard]] static QString GetNeighbor(const NFileReader& file, const QString& name);
};

}
