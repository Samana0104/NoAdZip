#include "NLockedDiskWriter.h"

#include <QRandomGenerator>
#include <QUuid>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NDiskLayout.h"
#include "NKeyMaker.h"
#include "NSectorCipher.h"

namespace NoAdZip
{

namespace
{

using NHash = QCryptographicHash;

constexpr size_t SECTOR = NSectorCipher::SECTOR_SIZE;
constexpr qsizetype KEY_SIZE = 64; // two keys of AES-256

QByteArray MakeRandom(qsizetype size)
{
    std::vector<quint32> numbers(static_cast<size_t>(size) / sizeof(quint32) + 1);
    QRandomGenerator::system()->fillRange(numbers.data(), static_cast<qsizetype>(numbers.size()));
    return { reinterpret_cast<const char*>(numbers.data()), size };
}

NSectorCipher MakeCipher(const QByteArray& key)
{
    return { key.first(KEY_SIZE / 2), key.sliced(KEY_SIZE / 2) };
}

// Encrypts whole sectors on their way to the file.
class NSectorSink final : public NByteSink
{
public:
    NSectorSink(NFileWriter& out, const QByteArray& key, quint64 firstSector)
        : out(out)
        , cipher(MakeCipher(key))
        , sector(firstSector)
    {
        this->pending.reserve(AT_ONCE);
    }

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override
    {
        while(size > 0)
        {
            const size_t count = std::min(size, AT_ONCE - this->pending.size());
            this->pending.insert(this->pending.end(), data, data + count);
            data += count;
            size -= count;
            if(this->pending.size() == AT_ONCE)
            {
                Flush();
            }
        }
    }

    // Fills up the last sector.
    void Finish()
    {
        this->pending.resize((this->pending.size() + SECTOR - 1) / SECTOR * SECTOR);
        Flush();
    }

private:
    static constexpr size_t AT_ONCE = 64 * 1024;

    void Flush()
    {
        for(size_t pos = 0; pos < this->pending.size(); pos += SECTOR)
        {
            this->cipher.EncryptSector(std::span(this->pending).subspan(pos, SECTOR), this->sector);
            this->sector++;
        }
        this->out.Write(this->pending);
        this->pending.clear();
    }

    NFileWriter& out;
    NSectorCipher cipher;
    quint64 sector;
    std::vector<quint8> pending;
};

void WriteDisk(const NPackLayout& disk, const NPackInput& input, NFileWriter& out, const QByteArray& key, quint64 firstSector)
{
    NSectorSink sink(out, key, firstSector);
    disk.Write(input, sink);
    sink.Finish();
}

// The head of a VeraCrypt volume. There are two that differ in their salt, in case that one gets damaged.
QByteArray MakeVeraHead(const QByteArray& password, const QByteArray& key, quint64 start, quint64 size)
{
    constexpr qsizetype SALT_SIZE = 64;
    constexpr int ROUNDS = 500'000;
    constexpr quint16 VERSION = 5;
    constexpr quint16 MIN_PROGRAM = 0x010B;
    constexpr size_t KEYS_SIZE = 256;
    constexpr size_t SUM_PLACE = 188;
    constexpr size_t EMPTY_SIZE = 16;
    NByteBuilder keys;
    keys.AddBytes(key);
    keys.Pad(KEYS_SIZE);
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("VERA"));
    head.AddBe(VERSION);
    head.AddBe(MIN_PROGRAM);
    head.AddBe(NCrc32::Update(0, keys.GetBytes().data(), keys.GetBytes().size()));
    head.AddBytes(std::vector<quint8>(EMPTY_SIZE));
    head.AddBe(quint64{ 0 }); // no hidden volume
    head.AddBe(size);
    head.AddBe(start);
    head.AddBe(size);
    head.AddBe(quint32{ 0 });
    head.AddBe(static_cast<quint32>(SECTOR));
    head.Pad(SUM_PLACE);
    head.AddBe(NCrc32::Update(0, head.GetBytes().data(), head.GetBytes().size()));
    head.AddBytes(keys.GetBytes());
    const QByteArray salt = MakeRandom(SALT_SIZE);
    std::vector<quint8> bytes = head.GetBytes();
    MakeCipher(NKeyMaker::MakePbkdf2(NHash::Sha512, password, salt, ROUNDS, KEY_SIZE)).EncryptSector(bytes, 0);
    return salt + QByteArrayView(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

void WriteVera(const NPackLayout& disk, const QByteArray& password, const NPackInput& input, NFileWriter& out)
{
    constexpr quint64 HEADS_SIZE = 128 * 1024; // for two heads, where the second one would be for a hidden volume
    const QByteArray key = MakeRandom(KEY_SIZE);
    const quint64 size = (disk.GetSize() + SECTOR - 1) / SECTOR * SECTOR;
    // Nobody can tell a hidden volume from random data.
    const auto writeHeads = [&]
    {
        const QByteArray head = MakeVeraHead(password, key, HEADS_SIZE, size);
        const QByteArray all = head + MakeRandom(static_cast<qsizetype>(HEADS_SIZE) - head.size());
        out.Write(reinterpret_cast<const quint8*>(all.constData()), static_cast<size_t>(all.size()));
    };
    writeHeads();
    WriteDisk(disk, input, out, key, HEADS_SIZE / SECTOR);
    writeHeads();
}

// Spreads the key over many pieces that are all needed to get it back.
QByteArray SplitKey(const QByteArray& key, int count)
{
    QByteArray pieces = MakeRandom(key.size() * (count - 1));
    QByteArray sum(key.size(), '\0');
    const auto mix = [&sum](const char* piece)
    {
        for(qsizetype index = 0; index < sum.size(); index++)
        {
            sum[index] = static_cast<char>(sum.at(index) ^ piece[index]);
        }
    };
    for(int piece = 0; piece < count - 1; piece++)
    {
        mix(pieces.constData() + piece * key.size());
        QByteArray mixed;
        for(quint32 number = 0; mixed.size() < sum.size(); number++)
        {
            NByteBuilder part;
            part.AddBe(number);
            part.AddBytes(sum.mid(mixed.size(), NHash::hashLength(NHash::Sha256)));
            mixed += NHash::hash(QByteArrayView(reinterpret_cast<const char*>(part.GetBytes().data()), static_cast<qsizetype>(part.GetBytes().size())), NHash::Sha256);
        }
        sum = mixed;
    }
    mix(key.constData());
    pieces += sum;
    return pieces;
}

void WriteLuks(const NPackLayout& disk, const QByteArray& password, const NPackInput& input, NFileWriter& out)
{
    constexpr qsizetype NAME_SIZE = 32;
    constexpr qsizetype SALT_SIZE = 32;
    constexpr qsizetype DIGEST_SIZE = 20;
    constexpr qsizetype ID_SIZE = 40;
    constexpr int SLOTS = 8;
    constexpr int ROUNDS = 1'000'000;
    constexpr int DIGEST_ROUNDS = 100'000;
    constexpr int PIECES = 4000;
    constexpr quint32 SLOT_USED = 0x00AC71F3;
    constexpr quint32 SLOT_FREE = 0x0000DEAD;
    constexpr quint32 FIRST_SLOT = 8; // in sectors, like everything here
    constexpr quint32 SLOT_SIZE = (KEY_SIZE * PIECES / SECTOR + 7) / 8 * 8;
    constexpr quint32 DATA_START = 4096;
    const QByteArray key = MakeRandom(KEY_SIZE);
    const QByteArray digestSalt = MakeRandom(SALT_SIZE);
    const QByteArray slotSalt = MakeRandom(SALT_SIZE);
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("LUKS\xBA\xBE"));
    head.AddBe(quint16{ 1 });
    head.AddBytes(QByteArrayLiteral("aes").leftJustified(NAME_SIZE, '\0'));
    head.AddBytes(QByteArrayLiteral("xts-plain64").leftJustified(NAME_SIZE, '\0'));
    head.AddBytes(QByteArrayLiteral("sha256").leftJustified(NAME_SIZE, '\0'));
    head.AddBe(DATA_START);
    head.AddBe(static_cast<quint32>(KEY_SIZE));
    head.AddBytes(NKeyMaker::MakePbkdf2(NHash::Sha256, key, digestSalt, DIGEST_ROUNDS, DIGEST_SIZE));
    head.AddBytes(digestSalt);
    head.AddBe(static_cast<quint32>(DIGEST_ROUNDS));
    head.AddBytes(QUuid::createUuid().toByteArray(QUuid::WithoutBraces).leftJustified(ID_SIZE, '\0'));
    for(quint32 slot = 0; slot < SLOTS; slot++)
    {
        head.AddBe(slot == 0 ? SLOT_USED : SLOT_FREE);
        head.AddBe(slot == 0 ? static_cast<quint32>(ROUNDS) : 0);
        head.AddBytes(slot == 0 ? slotSalt : QByteArray(SALT_SIZE, '\0'));
        head.AddBe(FIRST_SLOT + slot * SLOT_SIZE);
        head.AddBe(static_cast<quint32>(PIECES));
    }
    head.Pad(FIRST_SLOT * SECTOR);
    out.Write(head.GetBytes());
    const QByteArray pieces = SplitKey(key, PIECES);
    NSectorSink sink(out, NKeyMaker::MakePbkdf2(NHash::Sha256, password, slotSalt, ROUNDS, KEY_SIZE), 0);
    sink.Write(reinterpret_cast<const quint8*>(pieces.constData()), static_cast<size_t>(pieces.size()));
    sink.Finish();
    out.Write(std::vector<quint8>(static_cast<size_t>(DATA_START * SECTOR - out.GetPos())));
    WriteDisk(disk, input, out, key, 0);
}

}

QStringList NLockedDiskWriter::GetSuffixes() const
{
    return { QStringLiteral("hc"), QStringLiteral("luks") };
}

QList<NPackSlot> NLockedDiskWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiskLayout::GetSlots();
    return places;
}

bool NLockedDiskWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

bool NLockedDiskWriter::CanEncrypt() const
{
    return true;
}

void NLockedDiskWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QByteArray password = job.password.toUtf8();
    if(password.isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::ENCRYPTED);
    }
    const NPackLayout disk = NDiskLayout::Make(job, NDiskTable::NONE, false);
    if(job.suffix == QLatin1StringView("hc"))
    {
        WriteVera(disk, password, input, out);
    }
    else
    {
        WriteLuks(disk, password, input, out);
    }
}

}
