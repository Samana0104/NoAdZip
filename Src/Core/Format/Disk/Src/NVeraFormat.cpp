#include "NVeraFormat.h"

#include <QFileInfo>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NDiskCipher.h"
#include "NDiskVolumes.h"
#include "NFuzzMode.h"
#include "NKeyMaker.h"
#include "NRipemd160.h"

namespace NoAdZip
{

namespace
{

using NHash = QCryptographicHash;

constexpr quint64 SALT_SIZE = 64;
constexpr quint64 HEAD_SIZE = 512;
constexpr quint64 SECTOR = NSectorCipher::SECTOR_SIZE;
constexpr qsizetype KEY_SIZE = 64;
constexpr std::array<quint64, 2> PLACES{ 0, 65536 }; // of the volume, and of a hidden one in it

// How a key is made from the password. Nothing in the file says it.
struct NMethod
{
    std::optional<NHash::Algorithm> hash; // nothing for RIPEMD-160
    int rounds;
};

constexpr std::array<NMethod, 4> METHODS{ { { std::nullopt, 2000 }, { NHash::Sha512, 1000 }, { NHash::Sha512, 500'000 }, { NHash::Sha256, 500'000 } } };

struct NVolumePlace
{
    QByteArray key;
    NExtent data;
};

// Returns nothing if the key does not fit.
std::optional<NVolumePlace> ReadHead(const QByteArray& locked, const QByteArray& key)
{
    constexpr quint64 DATA_PLACE = 44;
    constexpr qsizetype KEYS_PLACE = 192;
    QByteArray head = locked;
    NSectorCipher(key.first(KEY_SIZE / 2), key.sliced(KEY_SIZE / 2)).DecryptSector({ reinterpret_cast<quint8*>(head.data()), static_cast<size_t>(head.size()) }, 0);
    if(!head.startsWith("VERA") && !head.startsWith("TRUE") && !IS_FUZZING)
    {
        return std::nullopt;
    }
    NByteParser parser(head);
    parser.Seek(DATA_PLACE);
    NVolumePlace place;
    place.data.offset = parser.ReadBe64();
    place.data.size = parser.ReadBe64();
    place.key = head.sliced(KEYS_PLACE, KEY_SIZE);
    return place;
}

std::optional<NVolumePlace> FindVolume(const NFileReader& file, const QByteArray& password)
{
    for(const NMethod& method : METHODS)
    {
        for(const quint64 place : PLACES)
        {
            const QByteArray head = file.Peek(place, HEAD_SIZE);
            if(head.size() != static_cast<qsizetype>(HEAD_SIZE))
            {
                continue;
            }
            const QByteArray salt = head.first(SALT_SIZE);
            const int rounds = IS_FUZZING ? 1 : method.rounds;
            const QByteArray key = method.hash ? NKeyMaker::MakePbkdf2(*method.hash, password, salt, rounds, KEY_SIZE) : NRipemd160::MakeKey(password, salt, rounds, KEY_SIZE);
            const std::optional<NVolumePlace> volume = ReadHead(head.sliced(SALT_SIZE), key);
            if(volume)
            {
                return volume;
            }
        }
    }
    return std::nullopt;
}

}

QStringList NVeraFormat::GetSuffixes() const
{
    return { QStringLiteral("hc"), QStringLiteral("tc") };
}

bool NVeraFormat::IsMatch(const NFileReader& file) const
{
    constexpr quint64 MIN_SIZE = 256 * 1024;
    const QString suffix = QFileInfo(file.GetPath()).suffix().toLower();
    return (GetSuffixes().contains(suffix) || IS_FUZZING) && file.GetSize() >= MIN_SIZE && file.GetSize() % SECTOR == 0;
}

NArchiveReaderPtr NVeraFormat::Open(const NFileReaderPtr& file) const
{
    const std::optional<NVolumePlace> volume = FindVolume(*file, file->GetPassword().toUtf8());
    if(!volume)
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    const auto cipher = std::make_shared<const NDiskCipher>(NDiskCipher::NMode::XTS, volume->key, SECTOR);
    const NFileReaderPtr plain = NDiskCipher::Open(cipher, file, volume->data, volume->data.offset);
    NArchiveReaderPtr reader = NDiskVolumes::OpenDisk(plain, std::nullopt);
    return reader;
}

}
