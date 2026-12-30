#pragma once

#include "NArchiveReader.h"

namespace NoAdZip
{

// Shows several archives as one.
class NNestedReader final : public NArchiveReader
{
public:
    // Adds the entries of an archive. rename: gives their new paths
    void Add(NArchiveReaderPtr reader, const std::function<QString(const QString& path)>& rename);

    [[nodiscard]] size_t GetGroupCount() const override;
    [[nodiscard]] quint64 GetGroupMemory() const override;
    [[nodiscard]] std::optional<NArchiveError> GetListError() const override;
    void CheckPassword() const override;
    void ReadGroup(size_t group, NEntrySink& sink) const override;

private:
    struct NPart
    {
        NArchiveReaderPtr reader;
        qsizetype firstEntry = 0;
        size_t firstGroup = 0;
    };

    std::vector<NPart> parts;
    size_t groupCount = 0;
};

}
