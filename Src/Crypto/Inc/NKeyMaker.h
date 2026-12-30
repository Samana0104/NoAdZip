#pragma once

#include <QByteArray>
#include <QCryptographicHash>
#include <QHash>
#include <QString>

namespace NoAdZip
{

// Makes keys from passwords. This is slow on purpose, so the results are kept for the next file with the same settings.
class NKeyMaker final
{
public:
    struct NRar5Keys
    {
        QByteArray key;
        QByteArray hashKey; // changes the checksums, so that they do not say anything about the data
        QByteArray check;   // the archive has the same value if the password is right
    };
    struct NRar3Keys
    {
        QByteArray key;
        QByteArray startBlock;
    };

    // PBKDF2, a standard. WinZip and EGG use it with SHA-1.
    [[nodiscard]] static QByteArray MakePbkdf2(QCryptographicHash::Algorithm algorithm, const QByteArray& password, const QByteArray& salt, int rounds, qsizetype size);

    [[nodiscard]] QByteArray Make7z(const QString& password, const QByteArray& salt, unsigned roundBits);
    [[nodiscard]] NRar3Keys MakeRar3(const QString& password, const QByteArray& salt);
    [[nodiscard]] NRar5Keys MakeRar5(const QString& password, const QByteArray& salt, unsigned roundBits);

private:
    // Returns the kept value, or makes it. Other threads that want the same value wait.
    [[nodiscard]] QByteArray Get(const QByteArray& id, const std::function<QByteArray()>& make);

    std::mutex mutex;
    QHash<QByteArray, QByteArray> kept;
};

using NKeyMakerPtr = std::shared_ptr<NKeyMaker>;

}
