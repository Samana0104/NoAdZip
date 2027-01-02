#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>

namespace NoAdZip
{

// Keys that the user has for games and consoles, by name. The app itself has none of them.
// Names are not case-sensitive. There can be several keys with the same name, because each game has its own.
class NKeyRing final
{
public:
    // Reads lines of "name = key". Keys are written in hexadecimal digits or in Base64, and lines that make no sense are skipped.
    // defaultName: for a line that is only a key
    [[nodiscard]] static NKeyRing FromText(const QString& text, const QString& defaultName = {});
    [[nodiscard]] QString ToText() const;
    // Returns nothing if the text is not a key.
    [[nodiscard]] static std::optional<QByteArray> ReadKey(const QString& text);

    void Add(const QString& name, const QByteArray& key);
    void Add(const NKeyRing& other);
    // The key that was added last comes first.
    [[nodiscard]] QList<QByteArray> GetKeys(const QString& name) const;
    [[nodiscard]] bool IsEmpty() const;

private:
    QHash<QString, QList<QByteArray>> keys;
};

}
