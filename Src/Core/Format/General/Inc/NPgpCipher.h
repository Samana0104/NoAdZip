#pragma once

#include <QCryptographicHash>

#include "NFileReader.h"
#include "NPgpPackets.h"

namespace NoAdZip
{

// The encryption of OpenPGP messages with a password
class NPgpCipher final
{
public:
    // Numbers of the standard
    static constexpr quint8 AES256 = 9;
    static constexpr quint8 SHA256 = 8;

    explicit NPgpCipher(QString password);

    // Reads how the password makes a key. Call this for each packet of this kind in front of the encrypted one.
    void AddSession(const QByteArray& packet);
    // Returns the packets inside. Throws WRONG_PASSWORD. data: the body of the encrypted packet
    [[nodiscard]] std::function<NSourcePtr()> Open(const NFileReaderPtr& data, NPgpKind kind);

    // Hashes the password again and again until size bytes went in.
    [[nodiscard]] static QByteArray HashPassword(QCryptographicHash::Algorithm algorithm, const QByteArray& password, const QByteArray& salt, quint64 size, qsizetype keySize);
    // The size in the short form
    [[nodiscard]] static quint64 GetHashedSize(quint8 code);

private:
    struct NKey
    {
        quint8 method = 0; // of the cipher
        QByteArray bytes;
    };

    [[nodiscard]] static qsizetype GetKeySize(quint8 method);
    [[nodiscard]] static NSourcePtr OpenFeedback(NSourcePtr source, const NKey& key, const QByteArray& startBlock);
    [[nodiscard]] static std::function<NSourcePtr()> OpenSealed(const NFileReaderPtr& data, NPgpKind kind, const NKey& key);

    QString password;
    std::vector<NKey> keys; // one of them opens the data
    QString problem;        // why a packet could not be used
};

}
