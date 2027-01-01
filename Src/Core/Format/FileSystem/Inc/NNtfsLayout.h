#pragma once

#include "NNtfsIndex.h"
#include "NNtfsRecord.h"
#include "NPackLayout.h"
#include "NPackTree.h"

namespace NoAdZip
{

// Makes a volume with NTFS.
class NNtfsLayout final
{
public:
    // size: of the volume. It gets larger if the files need more, and 0 is as small as possible.
    NNtfsLayout(const QList<NPackItem>& items, const QString& volumeName, quint64 size);

    [[nodiscard]] const NPackLayout& GetLayout() const;

private:
    using NKind = NNtfsRecord::NKind;
    using NPlace = NNtfsRecord::NPlace;
    using NBytes = std::vector<quint8>;

    // A file of the volume, which can also be one that NTFS itself needs
    struct NFile
    {
        const NPackNode* node = nullptr; // nullptr for files of the volume itself
        QString name;
        quint32 parent = 0;
        bool isFolder = false;
        quint32 flags = 0;
        quint64 time = 0;
        quint64 size = 0; // of the data
        NPlace data;
        NBytes link; // where a link leads
        std::vector<quint32> children;
        std::optional<NNtfsIndex> index; // the names in a folder
        NPlace indexPlace;
        NPlace bitmapPlace; // if there are too many blocks for the record
    };
    // The numbers of the files that NTFS itself needs
    enum NNumber : quint32
    {
        TABLE = 0,
        TABLE_COPY = 1,
        LOG = 2,
        VOLUME = 3,
        KINDS = 4,
        ROOT = 5,
        BITMAP = 6,
        BOOT = 7,
        BROKEN = 8,
        SECURITY = 9,
        LETTERS = 10,
        EXTENSIONS = 11,
        FIRST_RESERVED = 12,
        FIRST_UNUSED = 16,
        QUOTA = 24,
        OBJECT_IDS = 25,
        LINKS = 26,
        FIRST_FILE = 27
    };

    void AddSystemFiles();
    void AddFiles();
    void MakeIndexes();
    void MakeIndex(quint32 folder);
    void PlaceFiles();
    void MakeLayout();

    [[nodiscard]] NPlace Allocate(quint64 size);
    [[nodiscard]] static quint64 GetReference(quint32 number);
    [[nodiscard]] static quint16 GetSequence(quint32 number);
    [[nodiscard]] static NBytes MakeLink(const QString& target);
    [[nodiscard]] NBytes MakeName(quint32 number) const;
    [[nodiscard]] NBytes MakeStandard(const NFile& file) const;
    [[nodiscard]] QString ToUpper(const QString& name) const;
    static void AddIndex(NNtfsRecord& record, const NFile& file, const QString& name);
    void AddSpecialParts(NNtfsRecord& record, quint32 number) const;
    [[nodiscard]] NBytes MakeRecord(quint32 number) const;
    [[nodiscard]] NBytes MakeTable() const;
    [[nodiscard]] NBytes MakeTableBitmap() const;
    [[nodiscard]] NBytes MakeBitmap() const;
    [[nodiscard]] NBytes MakeBoot() const;
    [[nodiscard]] NBytes MakeSecurity() const;
    [[nodiscard]] static NBytes MakeKinds();
    [[nodiscard]] static NBytes MakeLetters();

    NPackTree tree;
    QString volumeName;
    quint64 wantedSize; // of the volume
    quint64 now;
    NBytes letters;           // the capital letter of each letter
    std::vector<NFile> files; // by their numbers
    NPlace tableBitmap;
    quint64 recordCount = 0;
    quint64 clusterCount = 0;
    quint64 nextCluster = 0;
    NPackLayout layout;
};

}
