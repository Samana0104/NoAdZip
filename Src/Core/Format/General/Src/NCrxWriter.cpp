#include "NCrxWriter.h"

#include <QCryptographicHash>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NEcdsaKey.h"
#include "NZipWriter.h"

namespace NoAdZip
{

namespace
{

// A field with bytes in the way of Protocol Buffers. The size has to be below 16384.
[[nodiscard]] QByteArray MakeField(quint32 number, const QByteArray& data)
{
    constexpr quint32 IS_BYTES = 2;
    constexpr int KIND_BITS = 3;
    constexpr int BITS = 7;
    constexpr quint32 MASK = 0x7F;
    constexpr quint32 GOES_ON = 0x80;
    QByteArray field;
    for(quint32 value : { number << KIND_BITS | IS_BYTES, static_cast<quint32>(data.size()) })
    {
        while(value > MASK)
        {
            field += static_cast<char>((value & MASK) | GOES_ON);
            value >>= BITS;
        }
        field += static_cast<char>(value);
    }
    return field + data;
}

}

QStringList NCrxWriter::GetSuffixes() const
{
    return { QStringLiteral("crx") };
}

QList<NPackSlot> NCrxWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
}

bool NCrxWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NCrxWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr qsizetype ID_SIZE = 16;
    constexpr quint32 VERSION = 3;
    constexpr quint32 FIELD_ID = 1;
    constexpr quint32 FIELD_KEY = 1;
    constexpr quint32 FIELD_SIGNATURE = 2;
    constexpr quint32 FIELD_PROOF = 3;
    constexpr quint32 FIELD_SIGNED = 10000;
    const QLatin1StringView manifest("manifest.json");
    NPackJob package = job;
    package.items.clear();
    bool hasManifest = false;
    for(const NPackItem& item : job.items)
    {
        hasManifest = hasManifest || item.path == manifest;
        if(!item.isDirectory)
        {
            package.items.push_back(item);
        }
    }
    if(!hasManifest)
    {
        throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, manifest);
    }

    const NEcdsaKey key;
    const QByteArray openKey = key.GetPublicKey();
    const QByteArray signedPart = MakeField(FIELD_ID, QCryptographicHash::hash(openKey, QCryptographicHash::Sha256).first(ID_SIZE));
    const auto makeHeader = [&openKey, &signedPart](const QByteArray& signature)
    {
        const QByteArray content = MakeField(FIELD_PROOF, MakeField(FIELD_KEY, openKey) + MakeField(FIELD_SIGNATURE, signature)) + MakeField(FIELD_SIGNED, signedPart);
        NByteBuilder header;
        header.AddBytes(QByteArrayLiteral("Cr24"));
        header.AddLe(VERSION);
        header.AddLe(static_cast<quint32>(content.size()));
        header.AddBytes(content);
        const std::vector<quint8> bytes = header.GetBytes();
        return bytes;
    };
    out.Write(makeHeader(QByteArray(NEcdsaKey::SIGNATURE_SIZE, '\0')));

    QCryptographicHash hash(QCryptographicHash::Sha256);
    NByteBuilder start;
    start.AddBytes(QByteArrayLiteral("CRX3 SignedData\0"));
    start.AddLe(static_cast<quint32>(signedPart.size()));
    start.AddBytes(signedPart);
    hash.addData(QByteArray(start.GetBytes()));
    out.SetWatcher([&hash](std::span<const quint8> data)
                   {
                       hash.addData(QByteArrayView(data.data(), static_cast<qsizetype>(data.size())));
                   });
    NZipWriter::Write(package, input, out, { .storedPaths = {}, .hasTimes = false, .isInOrder = true });
    out.SetWatcher(nullptr);
    out.WriteAt(0, makeHeader(key.Sign(hash.result())));
}

}
