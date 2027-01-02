#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// A database of Palm computers: a list of records. Kindle books are made of them too.
class NPalmDatabase final
{
public:
    static constexpr QByteArrayView BOOK{ "BOOKMOBI" };
    static constexpr QByteArrayView TEXT{ "TEXtREAd" };
    static constexpr QByteArrayView PICTURES{ "RBINCONT" }; // the large pictures of a Kindle book

    struct NRecord
    {
        NExtent data;
        QByteArray name; // the kind and the number of a resource, otherwise only the number
    };

    // Throws DAMAGED if the list is not valid.
    explicit NPalmDatabase(const NFileReaderPtr& file);

    static constexpr quint64 NAME_SIZE = 32;

    // The kind and the program, 4 letters each. Empty if the file is not long enough
    [[nodiscard]] static QByteArray GetKind(const NFileReader& file);
    // True if the list of records can be one. Most databases have no mark.
    [[nodiscard]] static bool IsValid(const NFileReader& file);
    [[nodiscard]] bool HasResources() const;
    [[nodiscard]] const std::vector<NRecord>& GetRecords() const;
    // An empty text if there is no such record
    [[nodiscard]] QByteArray Read(size_t index) const;

private:
    static constexpr quint64 KIND_POS = 60;
    static constexpr quint64 KIND_SIZE = 8;

    static constexpr quint64 HEADER_SIZE = 78;
    static constexpr quint64 RECORD_SIZE = 8;
    static constexpr quint64 RESOURCE_SIZE = 10;

    NFileReaderPtr file;
    bool hasResources = false;
    std::vector<NRecord> records;
};

}
