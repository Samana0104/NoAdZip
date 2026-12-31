#pragma once

#include <QByteArray>

#include "NFileReader.h"
#include "NSectorCipher.h"

namespace NoAdZip
{

// Finds the key of an encrypted APFS volume (FileVault) with the password of the user.
class NApfsKeys final
{
public:
    static constexpr qsizetype UUID_SIZE = 16;

    // keyBag: where the encrypted list of keys is in the container
    NApfsKeys(NFileReaderPtr file, const QByteArray& containerUuid, const NExtent& keyBag);

    // Throws ENCRYPTED or WRONG_PASSWORD if the password of the file is not the one of a user.
    [[nodiscard]] std::shared_ptr<const NSectorCipher> Unlock(const QByteArray& volumeUuid, quint64 blockSize) const;

private:
    struct NItem
    {
        QByteArray uuid;
        quint16 kind = 0;
        QByteArray data;
    };

    [[nodiscard]] std::vector<NItem> ReadBag(const QByteArray& uuid, const NExtent& place) const;

    NFileReaderPtr file;
    QByteArray containerUuid;
    NExtent keyBag;
};

}
