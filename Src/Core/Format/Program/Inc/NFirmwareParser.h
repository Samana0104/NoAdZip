#pragma once

#include <QSet>

#include "NFirmwareParts.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Takes UEFI firmware apart: volumes, the files in them, and the sections that the files consist of.
// The names of the result are those in NFirmwareParts.
class NFirmwareParser final
{
public:
    explicit NFirmwareParser(NPackedReader& reader);

    // The image of a whole flash chip, or a part of it, or an update for it
    void Parse(const QByteArray& image);

    // True if there is a volume or a list of areas at the start
    [[nodiscard]] static bool IsImage(const QByteArray& head, quint64 size);
    // Looks for a volume behind other data. Returns its position.
    [[nodiscard]] static std::optional<qsizetype> FindVolume(const QByteArray& data, qsizetype start);

    // The areas of a chip in their order, as the descriptor of Intel lists them. Empty if there is no descriptor.
    // size: of the whole chip, of which only the first part is needed
    struct NArea
    {
        QString name;
        quint64 start = 0;
        quint64 size = 0;
    };
    [[nodiscard]] static QList<NArea> ReadAreas(const QByteArray& head, quint64 size);

private:
    using NSectionKind = NFirmwareParts::NSection;

    // A piece of data that stays in memory for as long as it is needed
    struct NView
    {
        QByteArray data;
        qsizetype start = 0;
        qsizetype size = 0;

        [[nodiscard]] NView Cut(qsizetype offset, qsizetype length) const;
        [[nodiscard]] NView From(qsizetype offset) const;
        [[nodiscard]] QByteArray ToBytes() const;
        [[nodiscard]] QByteArray Peek(qsizetype offset, qsizetype length) const; // may return less
        [[nodiscard]] bool IsEmpty() const;                                      // only zeros, or only ones
    };
    struct NSection
    {
        quint8 kind = 0;
        NView body;
        QString guid;
        QString folder; // for the sections inside
        bool isOpen = false;
        std::vector<NSection> inner;
    };
    struct NVolumeHead
    {
        QString guid;
        QString name;
        qsizetype size = 0;
        qsizetype headerSize = 0; // where the files start
        quint32 attributes = 0;
        quint8 revision = 0;
        quint32 blockSize = 0;
        QByteArray start; // the first bytes, which some processors run. Empty if they are zero
        QByteArray extra; // what follows the name
    };

    void ParseImage(const NView& image, const QString& folder);
    [[nodiscard]] bool ParseCapsule(const NView& image, const QString& folder);
    void ParseUpdates(const NView& image, const QString& folder);
    void ParseVolume(const NView& volume, const QString& folder);
    void ParseFile(const NView& body, const QString& folder, quint8 type, QSet<QString>& names, NFirmwareParts::NRow& row, QList<NFirmwareParts::NRow>& inner);
    void AddSections(const std::vector<NSection>& sections, const QString& folder, const QString& name, const QString& place, QStringList& parts, QList<NFirmwareParts::NRow>& rows);

    // nullopt if the data does not consist of sections
    [[nodiscard]] std::optional<std::vector<NSection>> ReadSections(const NView& data, int depth);
    void OpenSection(NSection& section, const NView& whole, qsizetype headerSize, int depth);
    [[nodiscard]] bool OpenPacked(NSection& section, const NFirmwareParts::NPacking& packing, const NView& packed, int depth);
    [[nodiscard]] static QString FindName(const std::vector<NSection>& sections);

    [[nodiscard]] static std::optional<NVolumeHead> ReadVolumeHead(const NView& data);
    void AddFile(const QString& path, const NView& data);
    void AddFile(const QString& path, const QByteArray& data);
    [[nodiscard]] static QString MakeUnique(const QString& name, QSet<QString>& names);

    NPackedReader& reader;
    quint64 unpackedSize = 0; // of all sections
    size_t partCount = 0;
};

}
