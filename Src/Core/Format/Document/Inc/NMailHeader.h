#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>

namespace NoAdZip
{

// The lines at the start of a mail, or of one of its parts
class NMailHeader final
{
public:
    // A value with settings, such as text/plain; charset=utf-8
    struct NField
    {
        QByteArray value; // lowercase
        QMap<QByteArray, QString> settings;
    };

    // data: starts with the header. The rest is not used.
    explicit NMailHeader(const QByteArray& data);

    // True if the data starts with the header of a mail.
    [[nodiscard]] static bool IsMail(const QByteArray& data);

    [[nodiscard]] qsizetype GetSize() const; // with the empty line at the end
    [[nodiscard]] QByteArray Get(const QByteArray& name) const;
    [[nodiscard]] QString GetText(const QByteArray& name) const;
    [[nodiscard]] NField GetField(const QByteArray& name) const;
    [[nodiscard]] QString ToText() const; // all lines

private:
    struct NLine
    {
        QByteArray name; // as it is written
        QByteArray value;
    };

    std::vector<NLine> lines;
    qsizetype size = 0;
};

}
