#pragma once

#include "NArchiveFormat.h"
#include "NArchiveWriter.h"

namespace NoAdZip
{

enum class NVideoKind : quint8
{
    UNKNOWN,
    AVI,
    MP4,
    MATROSKA,
    TRANSPORT,
    PROGRAM,
    FLASH,
    OGG,
    ASF,
    MXF,
    IVF,
    AVC,
    HEVC,
    VVC,
    MPEG,
    MPEG4,
    AV1
};

// Keep compressed payloads in stream order. Everything between them belongs to the container.
class NVideoParts final
{
public:
    explicit NVideoParts(NFileReaderPtr file);

    [[nodiscard]] static QStringList GetSuffixes(NVideoKind family = NVideoKind::UNKNOWN);
    [[nodiscard]] static NVideoKind Identify(const NFileReader& file);
    [[nodiscard]] static NPackSlot GetSlot(bool isRequired);
    [[nodiscard]] static bool HasParts(const NPackJob& job);
    static void Restore(const NPackJob& job, const NPackInput& input, NByteSink& out);

    void Add(const QString& name, quint64 offset, quint64 size);
    [[nodiscard]] NArchiveReaderPtr Finish(NVideoKind kind);
    [[nodiscard]] NArchiveReaderPtr ReadMp4();
    [[nodiscard]] NArchiveReaderPtr ReadMatroska();
    void ReadTransport();
    void ReadProgram();
    void ReadFlash();
    void ReadOgg();
    void ReadAsf();
    void ReadMxf();
    void ReadIvf();
    void ReadElementary(NVideoKind kind);
    void ReadObu();

private:
    struct NPart final
    {
        quint64 offset;
        quint64 size;
        quint8 track;
    };

    void SetNalConfig(const QString& name, const QByteArray& data, bool isHevc);
    void DropBadConfigs();

    NFileReaderPtr file;
    QHash<QString, QByteArray> configs;
    QHash<QString, quint8> ids;
    QStringList names;
    std::vector<NPart> parts;
};

}
