#pragma once

#include <QByteArray>
#include <QList>
#include <QStringList>

namespace NoAdZip
{

// The facts about a game in a PARAM.SFO. Every PlayStation since the PSP has them.
class NParamTable final
{
public:
    enum class NKind : quint16
    {
        BYTES = 0x0004, // a text without a zero at its end
        TEXT = 0x0204,
        NUMBER = 0x0404
    };
    struct NField
    {
        QByteArray key;
        NKind kind = NKind::TEXT;
        QByteArray text;
        quint32 number = 0;
        quint32 maxSize = 0; // space for the value, or 0 for as much as it needs
    };

    static constexpr QByteArrayView MAGIC{ "\0PSF", 4 };

    // Throws DAMAGED.
    explicit NParamTable(const QByteArray& file);
    explicit NParamTable(QList<NField> fields);

    [[nodiscard]] QByteArray MakeFile() const;

    // A table with the columns key, value, type, and size
    [[nodiscard]] QByteArray MakeCsv() const;
    // Only the first two columns are needed. Throws UNSUPPORTED for values that do not fit their type.
    [[nodiscard]] static NParamTable FromCsv(const QByteArray& csv);

private:
    QList<NField> fields; // sorted by their keys
};

}
