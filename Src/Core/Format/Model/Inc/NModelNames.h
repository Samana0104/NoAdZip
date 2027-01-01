#pragma once

#include <QSet>
#include <QString>

namespace NoAdZip
{

// Many formats only allow letters, digits, and _ in names, and need another one for each thing.
class NModelNames final
{
public:
    // isPlain: only the letters of English
    explicit NModelNames(bool isPlain = true);

    // Puts a number behind names that were already given.
    [[nodiscard]] QByteArray Add(const QString& name);

private:
    bool isPlain;
    QSet<QByteArray> used; // in lowercase
};

}
