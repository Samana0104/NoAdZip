#include "NOffFormat.h"

#include <QRegularExpression>

#include "NArchiveError.h"
#include "NGamePack.h"
#include "NModelFiles.h"
#include "NTextScanner.h"

namespace NoAdZip
{

namespace
{

// The first word tells what the points have. ST: places in the texture, C: colors, N: directions, 4: four numbers for a point
[[nodiscard]] QRegularExpressionMatch MatchHead(const QByteArray& word)
{
    static const QRegularExpression HEAD(QStringLiteral("^(ST)?(C)?(N)?(4)?OFF$"));
    const QRegularExpressionMatch match = HEAD.match(QString::fromLatin1(word));
    return match;
}

// Reads lines without comments and empty ones.
class NLineReader final
{
public:
    explicit NLineReader(const NFileReaderPtr& file)
        : scanner(file)
    {
    }

    [[nodiscard]] QList<QByteArray> Read()
    {
        QByteArray line;
        while(line.isEmpty())
        {
            if(this->scanner.IsAtEnd())
            {
                ThrowDamaged();
            }
            line = this->scanner.ReadLine();
            const qsizetype comment = line.indexOf('#');
            line = (comment < 0 ? line : line.left(comment)).simplified();
        }
        const QList<QByteArray> words = line.split(' ');
        return words;
    }

private:
    NTextScanner scanner;
};

[[nodiscard]] std::vector<float> ToNumbers(const QList<QByteArray>& words)
{
    std::vector<float> numbers;
    for(const QByteArray& word : words)
    {
        bool isNumber = false;
        numbers.push_back(word.toFloat(&isNumber));
        if(!isNumber)
        {
            ThrowDamaged();
        }
    }
    return numbers;
}

template <size_t SIZE>
[[nodiscard]] std::array<float, SIZE> Take(const std::vector<float>& numbers, size_t start)
{
    std::array<float, SIZE> taken{};
    if(start + SIZE > numbers.size())
    {
        ThrowDamaged();
    }
    std::copy_n(numbers.begin() + static_cast<ptrdiff_t>(start), SIZE, taken.begin());
    return taken;
}

[[nodiscard]] NModelMeshPtr LoadMesh(const NFileReaderPtr& file)
{
    constexpr size_t AXES = 3;
    NLineReader lines(file);
    QList<QByteArray> counts = lines.Read();
    const QRegularExpressionMatch head = MatchHead(counts.front());
    counts.pop_front(); // the numbers can be on the first line too
    if(counts.isEmpty())
    {
        counts = lines.Read();
    }
    if(counts.front() == "BINARY")
    {
        ThrowUnsupported(QStringLiteral("OFF BINARY"));
    }
    const bool hasCoords = head.hasCaptured(1);
    const bool hasNormals = head.hasCaptured(3);
    const bool hasWeight = head.hasCaptured(4);
    const quint64 pointCount = counts.front().toULongLong();
    const quint64 faceCount = counts.value(1).toULongLong();
    NGamePack::CheckCount(pointCount, AXES * 2, file->GetSize());
    NGamePack::CheckCount(faceCount, 2, file->GetSize());

    auto mesh = std::make_shared<NModelMesh>();
    float colorScale = 1;
    for(quint64 number = 0; number < pointCount; number++)
    {
        const std::vector<float> numbers = ToNumbers(lines.Read());
        size_t pos = AXES + (hasWeight ? 1 : 0);
        mesh->points.push_back(Take<AXES>(numbers, 0));
        if(hasNormals)
        {
            mesh->normals.push_back(Take<AXES>(numbers, pos));
            pos += AXES;
        }
        const size_t coordCount = hasCoords ? 2 : 0;
        // Many programs write colors without saying so.
        if(numbers.size() >= pos + AXES + coordCount)
        {
            mesh->colors.push_back(Take<AXES>(numbers, pos));
            for(const float color : mesh->colors.back())
            {
                colorScale = color > 1 ? 1.0F / std::numeric_limits<quint8>::max() : colorScale;
            }
        }
        if(hasCoords)
        {
            mesh->coords.push_back(Take<2>(numbers, numbers.size() - 2));
        }
    }
    mesh->colors.resize(mesh->colors.size() == mesh->points.size() ? mesh->colors.size() : 0);
    for(std::array<float, AXES>& color : mesh->colors)
    {
        for(float& part : color)
        {
            part *= colorScale;
        }
    }
    for(quint64 number = 0; number < faceCount; number++)
    {
        const QList<QByteArray> words = lines.Read();
        const qsizetype count = words.front().toLongLong();
        if(count < 0 || count >= words.size())
        {
            ThrowDamaged();
        }
        for(qsizetype index = 1; index <= count; index++)
        {
            bool isNumber = false;
            const quint32 point = words[index].toUInt(&isNumber);
            if(!isNumber || point >= mesh->points.size())
            {
                ThrowDamaged();
            }
            mesh->corners.push_back({ point, hasCoords ? point : NModelMesh::NONE, hasNormals ? point : NModelMesh::NONE });
        }
        mesh->EndFace();
    }
    return mesh;
}

}

QStringList NOffFormat::GetSuffixes() const
{
    return { QStringLiteral("off") };
}

bool NOffFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 1024;
    static const QRegularExpression START(QStringLiteral("^(\\s|#[^\\r\\n]*[\\r\\n])*(ST)?C?N?4?OFF\\s+(#[^\\r\\n]*[\\r\\n]\\s*)*(BINARY|\\d+\\s+\\d+)"));
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const bool isMatch = head.contains("OFF") && QString::fromLatin1(head).contains(START);
    return isMatch;
}

NArchiveReaderPtr NOffFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    files.AddMesh({}, [file]
                  {
                      NModelMeshPtr mesh = LoadMesh(file);
                      return mesh;
                  });
    files.Finish();
    return reader;
}

}
