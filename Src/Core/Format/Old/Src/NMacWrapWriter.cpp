#include "NMacWrapWriter.h"

#include "NByteBuilder.h"
#include "NMacPack.h"
#include "NPackField.h"
#include "NWatchSink.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView RESOURCE_SLOT{ "resources" };

// Bytes as letters, with run lengths
class NHexSink final : public NByteSink
{
public:
    explicit NHexSink(NByteSink& sink)
        : sink(sink)
    {
    }

    using NByteSink::Write;
    void Write(const quint8* data, const size_t size) override
    {
        constexpr quint32 MAX_RUN = 255;
        for(const quint8 byte : std::span(data, size))
        {
            if(this->runCount > 0 && byte == this->runByte && this->runCount < MAX_RUN)
            {
                this->runCount++;
                continue;
            }
            WriteRun();
            this->runByte = byte;
            this->runCount = 1;
        }
        this->sink.Write(std::exchange(this->text, {}));
    }

    void Finish()
    {
        WriteRun();
        if(this->bitCount > 0)
        {
            AddLetter(this->bits << (LETTER_BITS - this->bitCount));
        }
        this->sink.Write(this->text);
    }

private:
    static constexpr unsigned LETTER_BITS = 6;

    void WriteRun()
    {
        constexpr quint8 REPEAT_MARK = 0x90;
        constexpr quint32 MIN_RUN = 4;
        const bool isRun = this->runCount >= MIN_RUN;
        for(quint32 index = 0; index < (isRun ? 1 : this->runCount); index++)
        {
            AddByte(this->runByte);
            if(this->runByte == REPEAT_MARK)
            {
                AddByte(0);
            }
        }
        if(isRun)
        {
            AddByte(REPEAT_MARK);
            AddByte(static_cast<quint8>(this->runCount));
        }
        this->runCount = 0;
    }

    void AddByte(const quint8 byte)
    {
        this->bits = this->bits << 8 | byte;
        this->bitCount += 8;
        while(this->bitCount >= LETTER_BITS)
        {
            this->bitCount -= LETTER_BITS;
            AddLetter(this->bits >> this->bitCount);
        }
        this->bits &= (1U << this->bitCount) - 1;
    }

    void AddLetter(const quint32 value)
    {
        constexpr qsizetype LINE_LENGTH = 64;
        if(this->column == LINE_LENGTH)
        {
            this->text += '\n';
            this->column = 0;
        }
        this->text += NMacFile::TEXT_LETTERS[value & ((1U << LETTER_BITS) - 1)];
        this->column++;
    }

    NByteSink& sink;
    QByteArray text;
    quint32 bits = 0;
    unsigned bitCount = 0;
    qsizetype column = 1; // The colon is there already.
    quint8 runByte = 0;
    quint32 runCount = 0;
};

void WriteText(const NMacPack::NSide& side, const NPackItem& item, const NPackInput& input, NFileWriter& out)
{
    out.Write(NMacFile::TEXT_MARK.toByteArray() + " 4.0)\n\n:");
    NHexSink text(out);
    quint16 crc = 0;
    NWatchSink sink(text, [&crc](const std::span<const quint8> data)
                    {
                        crc = NMacFile::GetCrc(crc, data);
                    });
    const auto writeCrc = [&text, &crc]
    {
        NByteBuilder bytes;
        bytes.AddBe(std::exchange(crc, quint16{ 0 }));
        text.Write(bytes.GetBytes());
    };
    NByteBuilder header;
    header.AddU8(static_cast<quint8>(side.mac.name.size()));
    header.AddBytes(side.mac.name);
    header.AddU8(0); // version
    header.AddBytes(side.mac.kind);
    header.AddBe(side.mac.flags);
    header.AddBe(NPackField::Fit<quint32>(item.size));
    header.AddBe(NPackField::Fit<quint32>(static_cast<quint64>(side.resource.size())));
    sink.Write(header.GetBytes());
    writeCrc();
    input.Copy(item, sink);
    writeCrc();
    sink.Write(side.resource);
    writeCrc();
    text.Finish();
    out.Write(QByteArrayLiteral(":\n"));
}

void WriteBinary(const NMacPack::NSide& side, const NPackItem& item, const NPackInput& input, NFileWriter& out)
{
    constexpr size_t BLOCK_SIZE = 128;
    constexpr quint8 VERSION = 130;     // MacBinary III
    constexpr quint8 MIN_VERSION = 129; // that can read this
    const auto pad = [&out](const quint64 size)
    {
        out.Write(QByteArray(static_cast<qsizetype>((BLOCK_SIZE - size % BLOCK_SIZE) % BLOCK_SIZE), '\0'));
    };
    const quint64 resourceSize = static_cast<quint64>(side.resource.size());
    NByteBuilder header;
    header.AddU8(0);
    header.AddU8(static_cast<quint8>(side.mac.name.size()));
    header.AddBytes(NPackField::Pad(side.mac.name, NMacPack::MAX_NAME));
    header.AddBytes(side.mac.kind);
    header.AddU8(static_cast<quint8>(side.mac.flags >> 8));
    header.AddBytes(QByteArray(8, '\0')); // place in the window, and a lock
    header.AddU8(0);
    header.AddBe(NPackField::Fit<quint32>(item.size));
    header.AddBe(NPackField::Fit<quint32>(resourceSize));
    header.AddBe(side.mac.created);
    header.AddBe(side.mac.modified);
    header.AddBe(quint16{ 0 }); // comment
    header.AddU8(static_cast<quint8>(side.mac.flags));
    header.AddBytes(QByteArrayLiteral("mBIN"));
    header.AddBytes(QByteArray(16, '\0'));
    header.AddU8(VERSION);
    header.AddU8(MIN_VERSION);
    const quint16 crc = NMacFile::GetCrc(0, header.GetBytes());
    header.AddBe(crc);
    header.Pad(BLOCK_SIZE);
    out.Write(header.GetBytes());
    input.Copy(item, out);
    pad(item.size);
    out.Write(side.resource);
    pad(resourceSize);
}

}

QStringList NMacWrapWriter::GetSuffixes() const
{
    return { QStringLiteral("hqx"), QStringLiteral("macbin") };
}

QList<NPackSlot> NMacWrapWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return {
        { NPackSlot::MAIN, NSlotKind::ONE_FILE, {}, true, {}, {} },
        { RESOURCE_SLOT, NSlotKind::ONE_FILE, { QStringLiteral("._*") }, false, {}, {} },
    };
}

void NMacWrapWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NPackItem& item = job.GetFile(NPackSlot::MAIN);
    const NPackItem* const resource = job.FindFile(RESOURCE_SLOT);
    QList<NPackItem> files{ item };
    if(resource)
    {
        files.push_back(*resource);
        files.back().path = NMacFile::GetResourcePath(item.path); // It may have another name.
    }
    const NMacPack::NSide side = NMacPack(files, input).Read(files.front());
    if(job.suffix == QStringLiteral("hqx"))
    {
        WriteText(side, item, input, out);
    }
    else
    {
        WriteBinary(side, item, input, out);
    }
}

}
