#include <QDir>
#include <QFile>
#include <QRandomGenerator>

#include "NDeflateEncoder.h"
#include "NLzmaPacker.h"
#include "NVectorSink.h"
#include "NZstdEncoder.h"

using namespace NoAdZip;

namespace
{

constexpr quint32 RANDOM_SEED = 7; // the same files every time
constexpr std::array LEVELS{ NPackLevel::FAST, NPackLevel::BEST };

void Write(const QString& dir, const QString& name, std::span<const quint8> data)
{
    QDir().mkpath(dir);
    QFile file(dir + QLatin1Char('/') + name);
    if(!file.open(QIODevice::WriteOnly) || file.write(reinterpret_cast<const char*>(data.data()), static_cast<qint64>(data.size())) != static_cast<qint64>(data.size()))
    {
        qFatal("cannot write %s", qPrintable(file.fileName()));
    }
}

std::vector<quint8> Join(quint8 first, std::span<const quint8> data)
{
    std::vector<quint8> joined{ first };
    joined.insert(joined.end(), data.begin(), data.end());
    return joined;
}

std::vector<quint8> MakeNoise(QRandomGenerator& random, size_t size)
{
    std::vector<quint8> noise(size);
    for(quint8& byte : noise)
    {
        byte = static_cast<quint8>(random.bounded(256));
    }
    return noise;
}

// Words, long repeats and noise, so that the encoders use most of what the methods offer
std::vector<std::vector<quint8>> MakeSamples(QRandomGenerator& random)
{
    constexpr int WORD_COUNT = 400;
    constexpr size_t REPEAT_SIZE = 3000;
    constexpr size_t NOISE_SIZE = 300;
    static const QList<QByteArray> WORDS{ "archive ", "file ", "zipper ", "folder ", "the ", "a ", "packs ", "opens ", "without ads\n" };
    std::vector<quint8> text;
    for(int index = 0; index < WORD_COUNT; index++)
    {
        const QByteArray& word = WORDS.at(random.bounded(WORDS.size()));
        text.insert(text.end(), word.begin(), word.end());
    }
    const std::vector<quint8> noise = MakeNoise(random, NOISE_SIZE);
    std::vector<quint8> mixed(REPEAT_SIZE, 'x');
    mixed.insert(mixed.end(), noise.begin(), noise.end());
    mixed.insert(mixed.end(), text.begin(), text.end());
    mixed.insert(mixed.end(), noise.begin(), noise.end());
    return { {}, { 'a' }, text, noise, mixed };
}

}

// Usage: NSeedMaker <folder>. Makes a folder with inputs for each fuzzer.
int main(int argc, char* argv[])
{
    if(argc != 2)
    {
        qFatal("usage: NSeedMaker <folder>");
    }
    const QString root = QString::fromLocal8Bit(argv[1]);
    QRandomGenerator random(RANDOM_SEED);

    const std::vector<std::vector<quint8>> samples = MakeSamples(random);
    for(size_t index = 0; index < samples.size(); index++)
    {
        const std::vector<quint8>& sample = samples[index];
        for(const NPackLevel level : LEVELS)
        {
            const QString name = QStringLiteral("sample%1-%2").arg(index).arg(static_cast<int>(level));
            const std::vector<quint8> deflated = NDeflateEncoder::Pack(sample, 0, true, level);
            Write(root + QStringLiteral("/NInflateFuzz"), name, Join(0, deflated));

            NLzmaPacker::NSettings settings = NLzmaPacker::GetSettings(level);
            settings.dictionarySize = 64 * 1024;
            const std::vector<quint8> lzma = NLzmaPacker(sample, settings).PackLzma();
            Write(root + QStringLiteral("/NLzmaFuzz"), name, Join(settings.props.ToByte(), lzma));
            constexpr quint8 DICTIONARY_PROPERTY = 8; // 64 KiB
            std::vector<quint8> lzma2 = NLzmaPacker(sample, settings).PackLzma2();
            lzma2.push_back(0); // the end mark
            Write(root + QStringLiteral("/NLzma2Fuzz"), name, Join(DICTIONARY_PROPERTY, lzma2));

            NVectorSink sink;
            const NOrderedPool::NStep write = NZstdEncoder(level).Encode(sample, 0, true, sink);
            write();
            Write(root + QStringLiteral("/NZstdFuzz"), name, sink.GetBytes());
        }
    }

    // There are no encoders for these. Noise is a good start, because almost any data means something to them.
    const QStringList others{ QStringLiteral("NPpmd7Fuzz"), QStringLiteral("NPpmd8Fuzz"), QStringLiteral("NRar2Fuzz"), QStringLiteral("NRar3Fuzz"), QStringLiteral("NRar5Fuzz") };
    for(const QString& other : others)
    {
        constexpr int NOISE_COUNT = 16;
        for(int index = 0; index < NOISE_COUNT; index++)
        {
            const std::vector<quint8> noise = MakeNoise(random, 64U << (index % 6));
            Write(root + QLatin1Char('/') + other, QStringLiteral("noise%1").arg(index), noise);
        }
    }
    return 0;
}
