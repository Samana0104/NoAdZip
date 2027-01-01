#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Builds one of the two headers of an rpm package: a list of numbered fields.
class NRpmHeader final
{
public:
    // region: the number of the field that covers all others
    explicit NRpmHeader(quint32 region);

    void AddText(quint32 tag, const QByteArray& text);
    // A text that could have translations
    void AddLocalText(quint32 tag, const QByteArray& text);
    void AddTexts(quint32 tag, const std::vector<QByteArray>& texts);
    void AddBytes(quint32 tag, const QByteArray& data);
    void AddShorts(quint32 tag, const std::vector<quint16>& values);
    void AddNumbers(quint32 tag, const std::vector<quint32>& values);
    void AddLongs(quint32 tag, const std::vector<quint64>& values);

    [[nodiscard]] QByteArray Build() const;

private:
    enum class NType : quint32
    {
        INT16 = 3,
        INT32 = 4,
        INT64 = 5,
        STRING = 6,
        BINARY = 7,
        STRING_ARRAY = 8,
        LOCAL_STRING = 9
    };

    struct NField
    {
        NType type;
        quint32 count;
        QByteArray data;
    };

    void Add(quint32 tag, NType type, size_t count, const QByteArray& data);

    quint32 region;
    std::map<quint32, NField> fields; // sorted, as rpm expects
};

}
