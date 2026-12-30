#include "NFileTree.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDirIterator>
#include <QFile>
#include <QRandomGenerator>

namespace NoAdZip
{

namespace
{

constexpr quint32 SEED = 7;
constexpr int WORD_COUNT = 60000;
constexpr int NUMBER_COUNT = 50000;
constexpr int NOISE_SIZE = 100000;
constexpr int CALL_COUNT = 9000;
constexpr qint64 SAMPLE_TIME = 1700000000; // seconds since 1970, even because zip counts in steps of two

template <typename T>
void Append(QByteArray& data, T value)
{
    data.append(reinterpret_cast<const char*>(&value), sizeof(value));
}

QByteArray MakeText(QRandomGenerator& random)
{
    static const QList<QByteArray> WORDS{ "archive", "file", "zipper", "folder", "the", "a", "of", "packs", "opens", "and", "without", "ads\n" };
    QByteArray text;
    for(int index = 0; index < WORD_COUNT; index++)
    {
        text += WORDS.at(random.bounded(WORDS.size())) + ' ';
    }
    return text;
}

// Looks enough like x86 code for the filters: many calls to the same functions.
QByteArray MakeCode(QRandomGenerator& random)
{
    QByteArray code("MZ");
    for(int index = 0; index < CALL_COUNT; index++)
    {
        code += "\x55\x8b\xec\xe8";
        const qint32 target = 0x4000 + random.bounded(8) * 0x100;
        Append(code, static_cast<qint32>(target - code.size()));
        code += static_cast<char>(random.bounded(256));
        code += "\x5d\xc3";
    }
    return code;
}

}

NFileTree NFileTree::MakeSample()
{
    QRandomGenerator random(SEED);
    QByteArray numbers;
    for(quint32 index = 0; index < NUMBER_COUNT; index++)
    {
        Append(numbers, index * index / 7);
    }
    QByteArray noise;
    for(int index = 0; index < NOISE_SIZE; index++)
    {
        noise += static_cast<char>(random.bounded(256));
    }

    NFileTree tree;
    tree.Add(QStringLiteral("readme.txt"), MakeText(random));
    tree.Add(QStringLiteral("empty.txt"), {});
    tree.Add(QStringLiteral("한글 폴더/이름이 긴 파일.txt"), QStringLiteral("압축을 푸는 시험입니다.\n").repeated(20).toUtf8());
    tree.Add(QStringLiteral("folder/numbers.bin"), numbers);
    tree.Add(QStringLiteral("folder/noise"), noise);
    tree.Add(QStringLiteral("folder/deep/code.exe"), MakeCode(random));
    tree.Add(QStringLiteral("folder/deep/zeros"), QByteArray(300000, '\0'));
    return tree;
}

NFileTree NFileTree::Read(const QString& dir)
{
    NFileTree tree;
    const QDir root(dir);
    QDirIterator iterator(dir, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
    while(iterator.hasNext())
    {
        QFile file(iterator.next());
        if(file.open(QIODevice::ReadOnly))
        {
            tree.Add(root.relativeFilePath(file.fileName()), file.readAll());
        }
    }
    return tree;
}

void NFileTree::Write(const QString& dir) const
{
    for(auto iterator = this->files.cbegin(); iterator != this->files.cend(); ++iterator)
    {
        QFile file(dir + QLatin1Char('/') + iterator.key());
        QDir().mkpath(QFileInfo(file).path());
        if(!file.open(QIODevice::WriteOnly) || file.write(iterator.value()) != iterator.value().size())
        {
            qFatal("cannot write %s", qPrintable(file.fileName()));
        }
        file.flush();
        file.setFileTime(QDateTime::fromSecsSinceEpoch(SAMPLE_TIME), QFileDevice::FileModificationTime);
    }
}

void NFileTree::Add(const QString& path, const QByteArray& content)
{
    this->files.insert(path, content);
}

const QMap<QString, QByteArray>& NFileTree::GetFiles() const
{
    return this->files;
}

QString NFileTree::GetDigest() const
{
    // Sorted by UTF-8 bytes, so that other programs can make the same digest easily.
    QMap<QByteArray, const QByteArray*> sorted;
    for(auto iterator = this->files.cbegin(); iterator != this->files.cend(); ++iterator)
    {
        sorted.insert(iterator.key().toUtf8(), &iterator.value());
    }
    const QByteArray zero(1, '\0');
    QCryptographicHash hash(QCryptographicHash::Sha1);
    for(auto iterator = sorted.cbegin(); iterator != sorted.cend(); ++iterator)
    {
        hash.addData(iterator.key() + zero + QByteArray::number(iterator.value()->size()) + zero);
        hash.addData(*iterator.value());
    }
    const QString digest = QString::fromLatin1(hash.result().toHex());
    return digest;
}

}
