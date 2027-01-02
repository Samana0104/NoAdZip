#pragma once

#include "NPalmDatabase.h"

namespace NoAdZip
{

// A table of a Kindle book, such as the list of chapters. Each entry has a name and numbers with tags.
class NMobiIndex final
{
public:
    struct NEntry
    {
        QByteArray name;
        std::map<quint8, std::vector<quint32>> values;

        // number: which of the values with this tag
        [[nodiscard]] std::optional<quint32> Get(quint8 tag, size_t number = 0) const;
    };

    // record: the first one of the table
    NMobiIndex(const NPalmDatabase& database, size_t record);

    [[nodiscard]] const std::vector<NEntry>& GetEntries() const;
    // A text that an entry points to
    [[nodiscard]] QByteArray GetLabel(quint32 offset) const;

private:
    struct NTag
    {
        quint8 tag = 0;
        quint8 valueCount = 0;
        quint8 mask = 0;
        bool isEnd = false; // of one byte with flags
    };

    void ReadTags(const QByteArray& record);
    void ReadRecord(const QByteArray& record);
    void ReadValues(NEntry& entry, QByteArrayView data) const;

    std::vector<NTag> tags;
    quint32 flagCount = 0;
    std::vector<NEntry> entries;
    std::vector<QByteArray> labels;
};

}
