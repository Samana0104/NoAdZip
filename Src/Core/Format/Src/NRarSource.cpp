#include "NRarSource.h"

#include <QMessageAuthenticationCode>
#include <QtEndian>

#include "NBlake2spChecksum.h"
#include "NChainSource.h"
#include "NChecksumSource.h"
#include "NCrc32.h"
#include "NRar2Decoder.h"
#include "NRar3Decoder.h"
#include "NRar5Decoder.h"
#include "NRarFilterSource.h"

namespace NoAdZip
{

namespace
{

// The checksum of the data, mixed with a key, so that it does not say anything about the data
class NRarMacChecksum final : public NChecksum
{
public:
    NRarMacChecksum(const NRarItem& item, QByteArray key)
        : expectedCrc(item.crc)
        , expectedHash(item.hash)
        , hash(item.hash.isEmpty() ? nullptr : std::make_unique<NBlake2spChecksum>(QByteArray()))
        , key(std::move(key))
    {
    }

    void Update(const quint8* data, size_t size) override
    {
        if(this->hash)
        {
            this->hash->Update(data, size);
        }
        else
        {
            this->crc = NCrc32::Update(this->crc, data, size);
        }
    }

    [[nodiscard]] bool IsMatch() const override
    {
        bool isMatch = true;
        if(this->hash)
        {
            isMatch = Mix(this->hash->GetHash()) == this->expectedHash;
        }
        else if(this->expectedCrc)
        {
            QByteArray bytes(sizeof(quint32), Qt::Uninitialized);
            qToLittleEndian<quint32>(this->crc, bytes.data());
            const QByteArray mixed = Mix(bytes);
            quint32 folded = 0;
            for(qsizetype pos = 0; pos < mixed.size(); pos += static_cast<qsizetype>(sizeof(quint32)))
            {
                folded ^= qFromLittleEndian<quint32>(mixed.constData() + pos);
            }
            isMatch = folded == *this->expectedCrc;
        }
        return isMatch;
    }

private:
    [[nodiscard]] QByteArray Mix(const QByteArray& value) const
    {
        QByteArray mixed = QMessageAuthenticationCode::hash(value, this->key, QCryptographicHash::Sha256);
        return mixed;
    }

    std::optional<quint32> expectedCrc;
    QByteArray expectedHash;
    std::unique_ptr<NBlake2spChecksum> hash;
    QByteArray key;
    quint32 crc = 0;
};

std::unique_ptr<NRarDecoder> MakeDecoder(int version, quint64 windowSize)
{
    std::unique_ptr<NRarDecoder> decoder;
    switch(version)
    {
    case 20:
    case 26:
        decoder = std::make_unique<NRar2Decoder>(windowSize);
        break;
    case 29:
    case 36:
        decoder = std::make_unique<NRar3Decoder>(windowSize);
        break;
    case 50:
    case 70:
        decoder = std::make_unique<NRar5Decoder>(windowSize, version == 70);
        break;
    case NRarItem::VERSION_UNKNOWN:
        ThrowUnsupported(QStringLiteral("RAR > 7"));
    default:
        ThrowUnsupported(QStringLiteral("RAR %1.%2").arg(version / 10).arg(version % 10));
    }
    return decoder;
}

}

NRarSource::NRarSource(NFileReaderPtr file, NKeyMakerPtr keys, std::vector<NRarItem> items)
    : file(std::move(file))
    , keys(std::move(keys))
    , items(std::move(items))
{
}

quint64 NRarSource::GetWindowSize(std::span<const NRarItem> items)
{
    quint64 size = 0;
    for(const NRarItem& item : items)
    {
        size = std::max(size, item.windowSize);
    }
    return size;
}

quint64 NRarSource::GetMemory(std::span<const NRarItem> items)
{
    const quint64 size = GetWindowSize(items) * 3 / 2;
    return size;
}

NSourcePtr NRarSource::Decrypt(const NRarItem& item, NSourcePtr source)
{
    constexpr int FIRST_VERSION_WITH_AES = 29;
    constexpr int VERSION_5 = 50;
    const NRarEncryption& encryption = *item.encryption;
    if(item.version == NRarItem::VERSION_UNKNOWN || item.version < FIRST_VERSION_WITH_AES)
    {
        ThrowUnsupported(QStringLiteral("RAR 2.0 AES"));
    }
    const QString password = this->file->GetPassword();
    if(item.version >= VERSION_5)
    {
        const NKeyMaker::NRar5Keys made = this->keys->MakeRar5(password, encryption.salt, encryption.roundBits);
        if(!encryption.check.isEmpty() && encryption.check != made.check)
        {
            throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
        }
        this->hashKey = encryption.hasMac ? made.hashKey : QByteArray();
        source = std::make_unique<NChainSource>(std::move(source), made.key, encryption.startBlock);
    }
    else
    {
        const NKeyMaker::NRar3Keys made = this->keys->MakeRar3(password, encryption.salt);
        source = std::make_unique<NChainSource>(std::move(source), made.key, made.startBlock);
    }
    return source;
}

NSourcePtr NRarSource::OpenItem(const NRarItem& item)
{
    if(item.isSplitBefore || item.isSplitAfter)
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, item.entry.path);
    }
    quint64 packedSize = 0;
    for(const NExtent& extent : item.extents)
    {
        packedSize += extent.size;
    }
    NSourcePtr source = std::make_unique<NFileSource>(this->file, item.extents);
    this->hashKey.clear();
    if(item.encryption)
    {
        source = Decrypt(item, std::move(source));
    }
    if(!item.isStored)
    {
        if(this->decoder && this->decoderVersion == item.version)
        {
            this->decoder->FinishFile();
        }
        else
        {
            this->decoder = MakeDecoder(item.version, GetWindowSize(this->items));
            this->decoderVersion = item.version;
        }
        this->decoder->StartFile(MakeInput(std::move(source)), packedSize, item.size);
        source = std::make_unique<NRarFilterSource>(*this->decoder);
    }
    if(!this->hashKey.isEmpty() && item.size)
    {
        source = std::make_unique<NChecksumSource>(std::move(source), *item.size, std::make_unique<NRarMacChecksum>(item, this->hashKey));
    }
    else if(!item.hash.isEmpty() && item.size)
    {
        source = std::make_unique<NChecksumSource>(std::move(source), *item.size, std::make_unique<NBlake2spChecksum>(item.hash));
    }
    return source;
}

size_t NRarSource::Read(quint8* out, size_t size)
{
    size_t count = 0;
    while(count == 0 && this->index < this->items.size())
    {
        if(!this->current)
        {
            this->current = OpenItem(this->items[this->index]);
        }
        count = this->current->Read(out, size);
        if(count == 0)
        {
            this->current.reset();
            this->index++;
        }
    }
    return count;
}

}
