#pragma once

#include "NFileWriter.h"
#include "NZfsObject.h"
#include "NZfsTable.h"

namespace NoAdZip
{

// Writes everything around the one dataset of a new ZFS pool: the list of datasets, which space is free, and the labels.
class NZfsPoolBuilder final
{
public:
    static constexpr quint64 DATA_START = 4ULL * 1024 * 1024; // addresses count from here

    // store: has written the dataset. wantedSize: of the disk, or 0
    NZfsPoolBuilder(NFileWriter& out, const NZfsStore& store, const NZfsStore::NPointer& dataset, NZfsStore::NMethod method, quint64 wantedSize);

    void Write();

private:
    using NType = NZfsObject::NType;
    using NSums = NZfsStore::NSums;
    using NRange = NZfsStore::NRange;

    // The space that is used when everything is written. It is found by trying, as the lists of it need space too.
    struct NState
    {
        NSums sums;
        std::vector<NRange> ranges;
        quint64 diskSize = 0;
        unsigned areaShift = 0;

        bool operator==(const NState&) const = default;
    };
    // The objects that describe a dataset or the group around it
    struct NFolder
    {
        quint64 dataset = 0;
        quint64 parent = 0;
        quint64 origin = 0;
        quint64 clones = 0;
        NSums sums;
        quint64 inner = 0; // used by the groups inside
    };

    // Writes the list of datasets with the given state, and returns the new one.
    [[nodiscard]] NState WriteList(const NState& state);
    void AddFolder(const NFolder& folder, NZfsTable properties, NZfsTable children);
    void AddDataset(const QByteArray& fields, NZfsTable extra);
    void AddTable(NType type, NZfsTable table, NType bonusType = {}, const QByteArray& bonus = {});
    void AddObject(const NZfsObject::NHead& head, const std::vector<std::vector<quint8>>& blocks);
    void AddEmptyList();
    void AddSpaceMaps(const NState& state);
    [[nodiscard]] QByteArray DescribeDataset() const;
    [[nodiscard]] QByteArray DescribeOrigin(bool isSnapshot) const;
    [[nodiscard]] static std::vector<quint8> DescribeArea(const NState& state, quint64 start, quint64& used);

    [[nodiscard]] QByteArray MakeConfig(const NState& state, bool isLabel) const;
    void WriteLabels(const NState& state);

    NFileWriter& out;
    const NZfsStore& files;
    NZfsStore::NPointer dataset;
    NZfsStore::NMethod method;
    quint64 wantedSize;
    quint64 time;
    quint64 poolNumber;
    quint64 diskNumber;
    std::array<quint64, 6> numbers{}; // of the datasets
    std::unique_ptr<NZfsStore> store;
    std::vector<std::vector<quint8>> objects;
    std::vector<std::pair<quint64, std::vector<quint8>>> blocks;
    NZfsStore::NPointer root{};
};

}
