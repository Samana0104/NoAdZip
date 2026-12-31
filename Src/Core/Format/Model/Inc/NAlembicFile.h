#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// The Ogawa container of Alembic files: a tree of objects, which have properties with one or more samples. Only the first sample is read.
class NAlembicFile final
{
public:
    static constexpr QByteArrayView MAGIC{ "Ogawa" };

    enum class NNumberKind
    {
        BOOL,
        UINT8,
        INT8,
        UINT16,
        INT16,
        UINT32,
        INT32,
        UINT64,
        INT64,
        HALF,
        FLOAT,
        DOUBLE
    };

    struct NProperty
    {
        QByteArray name;
        QByteArray details; // "key=value;key=value"
        bool isGroup = false;
        NNumberKind kind = NNumberKind::FLOAT;
        quint64 place = 0; // of its group in the file
    };
    using NProperties = std::vector<NProperty>;

    struct NObject
    {
        QByteArray name;
        QByteArray details;
        std::optional<size_t> parent; // its number in the list
        quint64 place = 0;
    };

    // Reads the list of objects. Throws NArchiveError.
    explicit NAlembicFile(NFileReaderPtr file);

    [[nodiscard]] const std::vector<NObject>& GetObjects() const; // parents come before their children
    // The value of a key in the details
    [[nodiscard]] static QByteArray GetDetail(const QByteArray& details, QByteArrayView key);

    // These are safe to use from several threads.
    [[nodiscard]] NProperties ReadProperties(const NObject& object) const;
    [[nodiscard]] NProperties ReadProperties(const NProperty& group) const;
    [[nodiscard]] static const NProperty* Find(const NProperties& properties, QByteArrayView name);
    // An empty list if there is no such property
    [[nodiscard]] std::vector<double> ReadNumbers(const NProperty* property) const;

private:
    using NChildren = std::vector<quint64>;

    [[nodiscard]] NChildren ReadGroup(quint64 place) const;
    [[nodiscard]] QByteArray ReadData(quint64 child) const;
    [[nodiscard]] NProperties ReadPropertyList(quint64 place) const;
    void AddChildren(quint64 place, const std::optional<size_t>& parent, int depth);

    NFileReaderPtr file;
    std::vector<NObject> objects;
    std::vector<QByteArray> sharedDetails;
};

}
