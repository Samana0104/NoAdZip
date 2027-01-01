#include "NMonkeyWriter.h"

#include <QCryptographicHash>
#include <QFileInfo>

#include "NByteBuilder.h"
#include "NMonkeyPacker.h"
#include "NSoundInput.h"
#include "NSoundPacker.h"
#include "NTagBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t WORD_SIZE = 4;

// The frames lie in one long row of words with the lowest byte first, which turns each group of four bytes around.
class NWordSink final : public NByteSink
{
public:
    NWordSink(NByteSink& sink, QCryptographicHash& checksum)
        : sink(sink)
        , checksum(checksum)
    {
    }

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override
    {
        this->bytes.insert(this->bytes.end(), data, data + size);
        WriteWords();
    }

    void Finish()
    {
        this->bytes.resize((this->bytes.size() + WORD_SIZE - 1) / WORD_SIZE * WORD_SIZE);
        WriteWords();
    }

private:
    void WriteWords()
    {
        const size_t size = this->bytes.size() / WORD_SIZE * WORD_SIZE;
        const std::span<quint8> words = std::span(this->bytes).first(size);
        for(size_t pos = 0; pos < size; pos += WORD_SIZE)
        {
            std::ranges::reverse(words.subspan(pos, WORD_SIZE));
        }
        this->sink.Write(words);
        this->checksum.addData(QByteArrayView(words));
        this->bytes.erase(this->bytes.begin(), this->bytes.begin() + static_cast<ptrdiff_t>(size));
    }

    NByteSink& sink;
    QCryptographicHash& checksum;
    std::vector<quint8> bytes;
};

}

QStringList NMonkeyWriter::GetSuffixes() const
{
    return { QStringLiteral("ape") };
}

QList<NPackSlot> NMonkeyWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NSoundInput::GetSlots();
    return places;
}

void NMonkeyWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 LIST_SIZE = 52;
    constexpr quint32 HEAD_SIZE = 24;
    constexpr quint16 HAS_NO_WAV_HEAD = 32;
    constexpr int FAST = 1000;
    constexpr int USUAL = 3000;
    constexpr int SLOW = 4000;
    const NSoundInput sound(job, input);
    NSoundPacker::CheckFormat(sound, NMonkeyPacker::MAX_CHANNELS, NMonkeyPacker::MAX_BITS, job.suffix);
    const quint64 count = sound.GetCount();
    if(count == 0)
    {
        ThrowUnsupported(job.suffix); // A file needs at least one frame.
    }
    NSoundFormat format = sound.GetFormat();
    format.bits = format.GetSampleSize() * 8;
    const int level = job.level == NPackLevel::FAST ? FAST : job.level == NPackLevel::NORMAL ? USUAL
                                                                                             : SLOW;
    const size_t blockSize = NMonkeyPacker::GetBlockSize(level);
    const quint64 frameCount = (count + blockSize - 1) / blockSize;
    if(frameCount > std::numeric_limits<quint32>::max() / WORD_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const size_t tableSize = static_cast<size_t>(frameCount) * WORD_SIZE;
    out.Write(std::vector<quint8>(LIST_SIZE + HEAD_SIZE + tableSize)); // this comes last

    const quint64 framesPos = out.GetPos();
    QCryptographicHash checksum(QCryptographicHash::Md5);
    NWordSink words(out, checksum);
    const std::vector<quint32> sizes = NSoundPacker::Run(
        sound, blockSize, [&format, level](std::span<const qint32> samples, [[maybe_unused]] quint64 number)
        {
            std::vector<quint8> packed = NMonkeyPacker::Pack(samples, format, level);
            return packed;
        },
        {}, words);
    words.Finish();
    const quint64 framesSize = out.GetPos() - framesPos;

    NByteBuilder head;
    head.AddLe(static_cast<quint16>(level));
    head.AddLe(HAS_NO_WAV_HEAD);
    head.AddLe(static_cast<quint32>(blockSize));
    head.AddLe(static_cast<quint32>(count - (frameCount - 1) * blockSize));
    head.AddLe(static_cast<quint32>(frameCount));
    head.AddLe(static_cast<quint16>(format.bits));
    head.AddLe(static_cast<quint16>(format.channels));
    head.AddLe(format.rate);
    quint64 pos = framesPos;
    for(const quint32 size : sizes)
    {
        head.AddLe(static_cast<quint32>(pos)); // Readers find out the higher bits on their own.
        pos += size;
    }
    checksum.addData(QByteArrayView(head.GetBytes()));
    NByteBuilder list;
    list.AddBytes(QByteArrayLiteral("MAC "));
    list.AddLe(static_cast<quint16>(NMonkeyPacker::VERSION));
    list.AddLe(quint16{ 0 });
    list.AddLe(LIST_SIZE);
    list.AddLe(HEAD_SIZE);
    list.AddLe(static_cast<quint32>(tableSize));
    list.AddLe(quint32{ 0 }); // the start of a WAV file
    list.AddLe(static_cast<quint32>(framesSize));
    list.AddLe(static_cast<quint32>(framesSize >> 32));
    list.AddLe(quint32{ 0 }); // the end of a WAV file
    list.AddBytes(checksum.result());
    list.AddBytes(head.GetBytes());
    out.WriteAt(0, list.GetBytes());
    out.Write(NTagBuilder::MakeApe(sound.GetTags(), sound.MakeCue(QFileInfo(out.GetPath()).fileName())));
}

}
