#pragma once

#include "NRefsStore.h"
#include "NRunSource.h"
#include "NVolume.h"

namespace NoAdZip
{

// ReFS of Windows 10 and later
class NRefsVolume final : public NVolume
{
public:
    explicit NRefsVolume(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    [[nodiscard]] quint64 GetRoot() const override;
    [[nodiscard]] std::optional<NNode> ReadNode(quint64 id) override;
    [[nodiscard]] std::vector<NName> ReadNames(quint64 id) override;
    [[nodiscard]] NSourcePtr OpenData(quint64 id) const override;

private:
    struct NPlace
    {
        NRefsStore::NPage page{};
        quint16 position = 0;
    };
    // A file has no number of its own, so each one that is found gets one.
    struct NItem
    {
        quint64 object = 0; // of a directory
        quint64 modified = 0;
        quint32 tag = 0;
        NPlace record; // of a file
    };
    struct NExtent
    {
        quint64 first = 0; // the cluster in the file
        quint64 count = 0;
        std::optional<quint64> cluster; // nothing for a hole
    };
    // The clusters of a file, and the ones that it shares with older versions
    struct NRecord
    {
        QByteArray reparse;
        QByteArray content; // of small files
        quint64 size = 0;
        quint64 validSize = 0; // the rest was never written, and is zero
        bool isEncrypted = false;
        std::map<quint64, std::vector<NExtent>, std::greater<>> versions; // the current one is the lowest
    };

    [[nodiscard]] quint64 AddItem(NItem item);
    [[nodiscard]] std::optional<quint64> FindMovedFile(const QByteArray& value, quint64 directory);
    [[nodiscard]] const QHash<quint64, NPlace>& GetRecords(quint64 directory);
    [[nodiscard]] NRecord ReadRecord(const QByteArray& value) const;
    void ReadData(NRecord& record, const NRefsStore::NRow& row, bool isMarked) const;
    [[nodiscard]] std::vector<NDataRun> MakeRuns(const NRecord& record) const;
    void AddClusters(std::vector<NDataRun>& runs, const NExtent& extent) const;

    NRefsStore store;
    std::vector<NItem> items;
    QHash<std::pair<quint64, quint64>, quint64> movedFiles;    // by the directory and the number in it
    QHash<quint64, QHash<quint64, NPlace>> recordsByDirectory; // of files with several names, or that were moved
};

}
