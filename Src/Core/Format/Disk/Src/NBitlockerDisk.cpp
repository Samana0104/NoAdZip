#include "NBitlockerDisk.h"

#include <QCryptographicHash>
#include <QRegularExpression>
#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NDiskCipher.h"
#include "NDiskMap.h"
#include "NFuzzMode.h"

namespace NoAdZip
{

namespace
{

using NHash = QCryptographicHash;
using NBlock = NBlockCipher::NBlock;

constexpr QByteArrayView MAGIC{ "-FVE-FS-" };
constexpr QByteArrayView STICK_MAGIC{ "MSWIN4.1" }; // on sticks, which also look like an empty FAT volume
constexpr QByteArrayView ID{ "\x3B\xD6\x67\x49\x29\x2E\xD8\x4A\x83\x99\xF6\xA3\x39\xE3\xD0\x01", 16 };
constexpr QByteArrayView CHANGING_ID{ "\x3B\x4D\xA8\x92\x80\xDD\x0E\x4D\x9E\x4E\xB1\xE3\x28\x4E\xAE\xD8", 16 };
constexpr quint64 MAGIC_PLACE = 3;
constexpr quint64 ID_PLACE = 160;
constexpr quint64 STICK_ID_PLACE = 424;
constexpr quint64 SECTOR = 512;
constexpr qsizetype ID_SIZE = 16;
constexpr qsizetype HASH_SIZE = 32;

enum class NEntryKind : quint16
{
    PROPERTY = 0,
    MASTER_KEY = 2,
    DATA_KEY = 3,
    START = 15 // where the first sectors of the drive are
};

enum class NValueKind : quint16
{
    KEY = 1,
    STRETCHED = 3,
    LOCKED_KEY = 5,
    MASTER_KEY = 8,
    PLACE = 15
};

// What opens a master key
enum class NLock : quint16
{
    NOTHING = 0, // while the protection is paused
    RECOVERY = 0x0800,
    PASSWORD = 0x2000
};

struct NEntry
{
    NEntryKind kind{};
    NValueKind value{};
    QByteArray data;
};

std::vector<NEntry> ReadEntries(const QByteArray& bytes)
{
    constexpr quint16 HEAD_SIZE = 8;
    std::vector<NEntry> entries;
    NByteParser parser(bytes);
    while(parser.GetLeft() >= HEAD_SIZE)
    {
        const quint16 size = parser.ReadLe16();
        NEntry entry;
        entry.kind = static_cast<NEntryKind>(parser.ReadLe16());
        entry.value = static_cast<NValueKind>(parser.ReadLe16());
        parser.Skip(sizeof(quint16));
        if(size < HEAD_SIZE || static_cast<quint64>(size - HEAD_SIZE) > parser.GetLeft())
        {
            break; // zeros until the end of the sector
        }
        entry.data = parser.ReadBytes(static_cast<quint64>(size - HEAD_SIZE));
        entries.push_back(std::move(entry));
    }
    return entries;
}

const NEntry* FindValue(const std::vector<NEntry>& entries, NValueKind kind)
{
    const auto found = std::ranges::find(entries, kind, &NEntry::value);
    return found == entries.end() ? nullptr : &*found;
}

// AES-CCM with a counter of three bytes. Returns nothing if the key is wrong.
QByteArray Unlock(const QByteArray& locked, const QByteArray& key)
{
    constexpr qsizetype NONCE_SIZE = 12;
    constexpr size_t BLOCK_SIZE = NBlockCipher::BLOCK_SIZE;
    constexpr quint8 COUNTER_FLAGS = 2;
    constexpr quint8 CHECK_FLAGS = 0x3A;
    constexpr qsizetype MAX_SIZE = 4096;
    if(locked.size() <= NONCE_SIZE + static_cast<qsizetype>(BLOCK_SIZE) || locked.size() > MAX_SIZE)
    {
        return {};
    }
    const NAes aes(key);
    NBlock counter{ COUNTER_FLAGS };
    std::ranges::copy(locked.first(NONCE_SIZE), counter.begin() + 1);
    QByteArray plain = locked.sliced(NONCE_SIZE);
    for(size_t pos = 0; pos < static_cast<size_t>(plain.size()); pos += BLOCK_SIZE)
    {
        NBlock mask = counter;
        qToBigEndian(static_cast<quint16>(pos / BLOCK_SIZE), mask.data() + BLOCK_SIZE - sizeof(quint16));
        aes.Encrypt(std::span(&mask, 1));
        for(size_t index = pos; index < std::min(pos + BLOCK_SIZE, static_cast<size_t>(plain.size())); index++)
        {
            plain[static_cast<qsizetype>(index)] = static_cast<char>(plain.at(static_cast<qsizetype>(index)) ^ mask[index - pos]);
        }
    }
    const QByteArray expected = plain.first(static_cast<qsizetype>(BLOCK_SIZE));
    plain.remove(0, static_cast<qsizetype>(BLOCK_SIZE));
    NBlock check = counter;
    check[0] = CHECK_FLAGS;
    qToBigEndian(static_cast<quint16>(plain.size()), check.data() + BLOCK_SIZE - sizeof(quint16));
    aes.Encrypt(std::span(&check, 1));
    for(size_t pos = 0; pos < static_cast<size_t>(plain.size()); pos += BLOCK_SIZE)
    {
        for(size_t index = pos; index < std::min(pos + BLOCK_SIZE, static_cast<size_t>(plain.size())); index++)
        {
            check[index - pos] ^= static_cast<quint8>(plain.at(static_cast<qsizetype>(index)));
        }
        aes.Encrypt(std::span(&check, 1));
    }
    const bool isRight = expected == QByteArrayView(reinterpret_cast<const char*>(check.data()), BLOCK_SIZE);
    return isRight || IS_FUZZING ? plain : QByteArray();
}

// An entry that was locked holds the head of an entry, the method, and the key.
QByteArray GetKey(const QByteArray& plain)
{
    constexpr qsizetype HEAD_SIZE = 12;
    return plain.size() > HEAD_SIZE ? plain.sliced(HEAD_SIZE) : QByteArray();
}

// A million rounds, to make guessing expensive
QByteArray Stretch(const QByteArray& start, const QByteArray& salt)
{
    constexpr quint64 ROUNDS = IS_FUZZING ? 1 : 0x100000;
    QByteArray block = QByteArray(HASH_SIZE, '\0') + start + salt + QByteArray(sizeof(quint64), '\0');
    for(quint64 round = 0; round < ROUNDS; round++)
    {
        qToLittleEndian(round, block.data() + block.size() - sizeof(round));
        NHash::hashInto(QSpan<char>(block.data(), HASH_SIZE), block, NHash::Sha256);
    }
    return block.first(HASH_SIZE);
}

QByteArray HashPassword(const QString& password)
{
    QByteArray bytes(password.size() * static_cast<qsizetype>(sizeof(char16_t)), '\0');
    qToLittleEndian<quint16>(password.utf16(), password.size(), bytes.data());
    const QByteArray hash = NHash::hash(NHash::hash(bytes, NHash::Sha256), NHash::Sha256);
    return hash;
}

// Eight groups of digits, each of which is a multiple of eleven. Returns nothing for other passwords.
QByteArray HashRecoveryKey(const QString& password)
{
    constexpr quint32 CHECK = 11;
    constexpr qsizetype DIGITS = 6;
    constexpr qsizetype ALL_DIGITS = 48;
    static const QRegularExpression SEPARATORS(QStringLiteral("[-\\s]"));
    const QString digits = QString(password).remove(SEPARATORS);
    QByteArray bytes;
    for(qsizetype pos = 0; digits.size() == ALL_DIGITS && pos < ALL_DIGITS; pos += DIGITS)
    {
        bool isNumber = false;
        const quint32 number = digits.sliced(pos, DIGITS).toUInt(&isNumber);
        if(!isNumber || number % CHECK != 0 || number / CHECK > std::numeric_limits<quint16>::max())
        {
            return {};
        }
        std::array<char, sizeof(quint16)> half;
        qToLittleEndian(static_cast<quint16>(number / CHECK), half.data());
        bytes += QByteArrayView(half);
    }
    const QByteArray hash = bytes.isEmpty() ? QByteArray() : NHash::hash(bytes, NHash::Sha256);
    return hash;
}

// Everything about the drive that is not its data
struct NNotes
{
    quint16 version = 0;
    quint64 lockedSize = 0; // The rest of the drive is not encrypted yet.
    quint64 start = 0;      // where the first sectors are
    quint64 startSize = 0;
    std::array<quint64, 3> places{};
    quint32 method = 0;
    std::vector<NEntry> entries;
};

NNotes ReadNotes(const NFileReader& file, const quint64 place)
{
    constexpr quint64 SIZE = 65536;
    constexpr quint64 HEAD_SIZE = 64;
    constexpr quint64 LIST_HEAD_SIZE = 48;
    constexpr quint64 METHOD_PLACE = 36;
    const QByteArray bytes = file.Peek(place, SIZE);
    if(!bytes.startsWith(MAGIC))
    {
        ThrowDamaged();
    }
    NByteParser parser(bytes);
    NNotes notes;
    parser.Skip(MAGIC.size() + sizeof(quint16));
    notes.version = parser.ReadLe16();
    parser.Skip(sizeof(quint32));
    notes.lockedSize = parser.ReadLe64();
    parser.Skip(sizeof(quint32));
    notes.startSize = parser.ReadLe32() * SECTOR;
    for(quint64& other : notes.places)
    {
        other = parser.ReadLe64();
    }
    notes.start = parser.ReadLe64();
    const quint32 size = parser.ReadLe32();
    parser.Seek(HEAD_SIZE + METHOD_PLACE);
    notes.method = parser.ReadLe32();
    parser.Seek(HEAD_SIZE + LIST_HEAD_SIZE);
    notes.entries = ReadEntries(parser.ReadBytes(std::clamp<quint64>(size, LIST_HEAD_SIZE, parser.GetLeft() + LIST_HEAD_SIZE) - LIST_HEAD_SIZE));
    return notes;
}

// The lock of a master key, and what is needed to open it
struct NMaster
{
    NLock lock{};
    std::vector<NEntry> entries;
};

QByteArray OpenMaster(const NMaster& master, const QByteArray& hash)
{
    constexpr qsizetype METHOD_SIZE = 4;
    constexpr qsizetype SALT_SIZE = 16;
    const NEntry* const locked = FindValue(master.entries, NValueKind::LOCKED_KEY);
    const NEntry* const plain = FindValue(master.entries, NValueKind::KEY);
    const NEntry* const stretched = FindValue(master.entries, NValueKind::STRETCHED);
    QByteArray key;
    if(locked == nullptr)
    {
        return key;
    }
    if(master.lock == NLock::NOTHING && plain != nullptr && plain->data.size() == METHOD_SIZE + HASH_SIZE)
    {
        key = GetKey(Unlock(locked->data, plain->data.sliced(METHOD_SIZE)));
    }
    else if(master.lock != NLock::NOTHING && !hash.isEmpty() && stretched != nullptr && stretched->data.size() >= METHOD_SIZE + SALT_SIZE)
    {
        key = GetKey(Unlock(locked->data, Stretch(hash, stretched->data.sliced(METHOD_SIZE, SALT_SIZE))));
    }
    return key.size() == HASH_SIZE ? key : QByteArray();
}

QByteArray FindMasterKey(const NFileReader& file, const NNotes& notes)
{
    constexpr qsizetype HEAD_SIZE = 28;
    constexpr qsizetype LOCK_PLACE = 26;
    std::vector<NMaster> masters;
    for(const NEntry& entry : notes.entries)
    {
        if(entry.kind == NEntryKind::MASTER_KEY && entry.value == NValueKind::MASTER_KEY && entry.data.size() >= HEAD_SIZE)
        {
            masters.push_back({ static_cast<NLock>(qFromLittleEndian<quint16>(entry.data.constData() + LOCK_PLACE)), ReadEntries(entry.data.sliced(HEAD_SIZE)) });
        }
    }
    QByteArray key;
    for(const NMaster& master : masters)
    {
        key = key.isEmpty() && master.lock == NLock::NOTHING ? OpenMaster(master, {}) : key;
    }
    if(!key.isEmpty())
    {
        return key;
    }
    const auto isPossible = [](const NMaster& master)
    {
        return master.lock == NLock::PASSWORD || master.lock == NLock::RECOVERY;
    };
    if(std::ranges::none_of(masters, isPossible))
    {
        ThrowUnsupported(QStringLiteral("BitLocker without a password or a recovery key"));
    }
    const QString password = file.GetPassword();
    const QByteArray recoveryHash = HashRecoveryKey(password);
    // Trying a password takes long, and it is clear at once whether something is a recovery key.
    std::ranges::stable_partition(masters, [](const NMaster& master)
                                  {
                                      return master.lock == NLock::RECOVERY;
                                  });
    for(const NMaster& master : masters)
    {
        if(key.isEmpty() && isPossible(master))
        {
            key = OpenMaster(master, master.lock == NLock::RECOVERY ? recoveryHash : HashPassword(password));
        }
    }
    if(key.isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::WRONG_PASSWORD);
    }
    return key;
}

std::shared_ptr<const NDiskCipher> MakeCipher(const quint32 method, const QByteArray& key, const size_t sectorSize)
{
    constexpr quint32 FIRST_METHOD = 0x8000;
    constexpr qsizetype SHORT_KEY = 16;
    struct NMethod
    {
        NDiskCipher::NMode mode;
        qsizetype keySize; // of AES
        bool hasHalves;
    };
    using NMode = NDiskCipher::NMode;
    constexpr std::array<NMethod, 6> METHODS{ { { NMode::DIFFUSER, SHORT_KEY, true }, { NMode::DIFFUSER, HASH_SIZE, true }, { NMode::CHAIN_PLACE, SHORT_KEY, false }, { NMode::CHAIN_PLACE, HASH_SIZE, false }, { NMode::XTS, SHORT_KEY, true }, { NMode::XTS, HASH_SIZE, true } } };
    const quint32 index = (method & 0xFFFF) - FIRST_METHOD;
    if(index >= METHODS.size())
    {
        ThrowUnsupported(QStringLiteral("BitLocker method %1").arg(method, 0, 16));
    }
    const NMethod& found = METHODS[index];
    const qsizetype second = found.mode == NMode::DIFFUSER ? HASH_SIZE : found.keySize; // Short keys do not use their whole place.
    if(key.size() < (found.hasHalves ? second + found.keySize : found.keySize))
    {
        ThrowDamaged();
    }
    const QByteArray used = key.first(found.keySize) + (found.hasHalves ? key.sliced(second, found.keySize) : QByteArray());
    std::shared_ptr<const NDiskCipher> cipher = std::make_shared<const NDiskCipher>(found.mode, used, sectorSize, sectorSize);
    return cipher;
}

// The first version, of Windows Vista, leaves the start of the drive plain, but changes its first sector.
NFileReaderPtr MakePlainStart(const NFileReaderPtr& file, const quint64 size, const quint64 mirrorPlace)
{
    constexpr qsizetype MIRROR_FIELD = 56;
    QByteArray start = file->ReadBlock(0, size);
    start.replace(static_cast<qsizetype>(MAGIC_PLACE), MAGIC.size(), "NTFS    ");
    qToLittleEndian(mirrorPlace, start.data() + MIRROR_FIELD);
    const auto read = [start](const quint64 offset, quint8* const out, const size_t wanted)
    {
        const size_t count = static_cast<size_t>(std::min<quint64>(wanted, static_cast<quint64>(start.size()) - std::min(offset, static_cast<quint64>(start.size()))));
        std::memcpy(out, start.constData() + offset, count);
        return count;
    };
    NFileReaderPtr plain = std::make_shared<NFileReader>(file, size, read);
    return plain;
}

}

bool NBitlockerDisk::IsMatch(const NFileReader& file)
{
    const QByteArray sector = file.Peek(0, SECTOR);
    const QByteArray name = sector.mid(MAGIC_PLACE, MAGIC.size());
    const bool isMatch = name == MAGIC || (name == STICK_MAGIC && sector.mid(STICK_ID_PLACE, ID_SIZE) == ID);
    return isMatch;
}

NFileReaderPtr NBitlockerDisk::Open(const NFileReaderPtr& file)
{
    constexpr quint64 SECTOR_SIZE_PLACE = 11;
    constexpr quint64 OLD_PLACE = 56;
    constexpr quint64 OLD_NOTES_SIZE = 16384;
    constexpr quint64 NOTES_SIZE = 65536;
    constexpr quint64 OLD_START_SIZE = 8192;
    const QByteArray sector = file->ReadBlock(0, SECTOR);
    const bool isStick = sector.mid(MAGIC_PLACE, MAGIC.size()) == STICK_MAGIC;
    const QByteArray id = sector.mid(isStick ? STICK_ID_PLACE : ID_PLACE, ID_SIZE);
    if(id == CHANGING_ID)
    {
        ThrowUnsupported(QStringLiteral("BitLocker that is not finished yet"));
    }
    NByteParser parser(sector);
    parser.Seek(SECTOR_SIZE_PLACE);
    const quint16 sectorSize = parser.ReadLe16();
    const quint8 clusterSectors = parser.ReadU8();
    parser.Seek(id == ID ? (isStick ? STICK_ID_PLACE : ID_PLACE) + ID_SIZE : OLD_PLACE);
    const quint64 place = parser.ReadLe64() * (id == ID ? 1 : quint64{ sectorSize } * clusterSectors);
    const NNotes notes = ReadNotes(*file, place);
    const bool isOld = notes.version == 1;
    if(notes.version != 1 && notes.version != 2)
    {
        ThrowUnsupported(QStringLiteral("BitLocker %1").arg(notes.version));
    }

    const QByteArray master = FindMasterKey(*file, notes);
    QByteArray key;
    NExtent start{ notes.start, notes.startSize };
    for(const NEntry& entry : notes.entries)
    {
        if(entry.kind == NEntryKind::DATA_KEY && entry.value == NValueKind::LOCKED_KEY)
        {
            key = GetKey(Unlock(entry.data, master));
        }
        else if(entry.kind == NEntryKind::START && entry.value == NValueKind::PLACE && entry.data.size() >= static_cast<qsizetype>(sizeof(quint64) * 2))
        {
            start = { qFromLittleEndian<quint64>(entry.data.constData()), qFromLittleEndian<quint64>(entry.data.constData() + sizeof(quint64)) };
        }
    }
    const quint64 size = file->GetSize() / sectorSize * sectorSize;
    const quint64 lockedSize = isOld || notes.lockedSize == 0 ? size : std::min(notes.lockedSize, size);
    const NFileReaderPtr plain = NDiskCipher::Open(MakeCipher(notes.method, key, sectorSize), file, { 0, lockedSize });

    // The places of the notes read as zeros, and so does the one where the first sectors really are.
    std::vector<NExtent> holes;
    for(const quint64 other : notes.places)
    {
        holes.push_back({ other, isOld ? OLD_NOTES_SIZE : NOTES_SIZE });
    }
    if(!isOld)
    {
        holes.push_back(start);
    }
    std::ranges::sort(holes, {}, &NExtent::offset);
    NDiskMap map(plain, size);
    quint64 pos = isOld ? std::min(OLD_START_SIZE, size) : std::min(start.size, lockedSize);
    if(isOld)
    {
        map.AddOther(MakePlainStart(file, pos, notes.start), 0, pos);
    }
    else if(pos > 0)
    {
        map.AddData(start.offset, pos);
    }
    for(const NExtent& hole : holes)
    {
        const quint64 first = std::clamp(hole.offset, pos, lockedSize);
        const quint64 end = std::clamp(hole.offset + std::min(hole.size, size), first, lockedSize);
        if(first > pos)
        {
            map.AddData(pos, first - pos);
        }
        if(end > first)
        {
            map.AddFill(end - first);
        }
        pos = end;
    }
    if(lockedSize > pos)
    {
        map.AddData(pos, lockedSize - pos);
    }
    if(lockedSize < size)
    {
        map.AddOther(file, lockedSize, size - lockedSize);
    }
    NFileReaderPtr disk = map.MakeDisk();
    return disk;
}

}
