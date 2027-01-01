#pragma once

#include <QString>

#include "NByteBuilder.h"

namespace NoAdZip
{

// Makes the description of a file on a volume with NTFS. It is a list of attributes.
class NNtfsRecord final
{
public:
    enum class NKind : quint32
    {
        STANDARD = 0x10,
        NAME = 0x30,
        VOLUME_NAME = 0x60,
        VOLUME_INFO = 0x70,
        DATA = 0x80,
        INDEX_ROOT = 0x90,
        INDEX_BLOCKS = 0xA0,
        BITMAP = 0xB0,
        LINK = 0xC0
    };
    // Where the data of an attribute is, in clusters
    struct NPlace
    {
        quint64 size = 0;
        quint64 start = 0;
        quint64 count = 0;
    };

    static constexpr size_t SIZE = 1024;
    static constexpr quint64 CLUSTER_SIZE = 4096;

    // These have to come in the order of their kinds and names.
    void AddValue(NKind kind, const QString& name, std::span<const quint8> value);
    void AddStream(NKind kind, const QString& name, const NPlace& place);
    // The list of broken clusters, which are none. Its size is that of the volume.
    void AddHole(const QString& name, quint64 clusterCount);

    enum NFlags : quint16
    {
        UNUSED = 0,
        USED = 1,
        IS_FOLDER = 2,
        IS_EXTENSION = 4,
        HAS_OTHER_INDEX = 8
    };
    [[nodiscard]] std::vector<quint8> Finish(quint32 number, quint16 sequence, int flags) const;

private:
    void AddRuns(NKind kind, const QString& name, const NPlace& place, quint64 writtenSize, std::span<const quint8> runs);
    void AddHeader(NKind kind, const QString& name, size_t size, bool isOutside, size_t nameStart);
    [[nodiscard]] static std::vector<quint8> GetNumber(quint64 value);

    NByteBuilder attributes;
    quint16 count = 0;
    quint16 nameCount = 0;
};

}
