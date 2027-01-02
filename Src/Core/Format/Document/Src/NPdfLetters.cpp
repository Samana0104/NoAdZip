#include "NPdfLetters.h"

#include <QFile>
#include <QHash>
#include <QtEndian>

#include "NByteParser.h"
#include "NGamePack.h"
#include "NInputBuffer.h"
#include "NMemorySource.h"
#include "NXzDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t TABLE_COUNT = 11; // the first one has the names

struct NTables
{
    QHash<QByteArray, quint16> names;
    std::array<std::vector<quint16>, TABLE_COUNT> letters;
};

[[nodiscard]] const NTables& GetTables()
{
    static const NTables TABLES = []
    {
        constexpr quint64 MAX_SIZE = 4ULL * 1024 * 1024;
        constexpr int HEX = 16;
        NTables tables;
        QFile resource(QStringLiteral(":/Res/Data/pdf.xz"));
        if(!resource.open(QIODevice::ReadOnly))
        {
            return tables;
        }
        NXzDecoder decoder(MakeInput(std::make_unique<NMemorySource>(resource.readAll())));
        NByteParser data(NGamePack::ReadAll(decoder, MAX_SIZE));
        for(const QByteArray& line : data.ReadBytes(data.ReadLe32()).split('\n'))
        {
            const qsizetype gap = line.indexOf(' ');
            tables.names.insert(line.left(gap), line.sliced(gap + 1).toUShort(nullptr, HEX));
        }
        for(size_t table = 1; table < TABLE_COUNT; table++)
        {
            const QByteArray bytes = data.ReadBytes(data.ReadLe32());
            tables.letters[table].resize(static_cast<size_t>(bytes.size()) / sizeof(quint16));
            qFromLittleEndian<quint16>(bytes.constData(), static_cast<qsizetype>(tables.letters[table].size()), tables.letters[table].data());
        }
        return tables;
    }();
    return TABLES;
}

}

std::span<const quint16> NPdfLetters::GetTable(const NTable table)
{
    return GetTables().letters[static_cast<size_t>(table)];
}

QString NPdfLetters::Find(const QByteArray& name)
{
    constexpr int HEX = 16;
    constexpr qsizetype UNIT_DIGITS = 4;
    const auto found = GetTables().names.constFind(name);
    const qsizetype dot = name.indexOf('.');
    QString letter;
    if(found != GetTables().names.cend())
    {
        letter = QChar(*found);
    }
    else if(dot > 0)
    {
        letter = Find(name.left(dot)); // another form of the same letter
    }
    else if(name.startsWith("uni"))
    {
        for(qsizetype pos = 3; pos + UNIT_DIGITS <= name.size(); pos += UNIT_DIGITS)
        {
            letter += QChar(name.sliced(pos, UNIT_DIGITS).toUShort(nullptr, HEX));
        }
    }
    else if(name.startsWith('u'))
    {
        bool isNumber = false;
        const uint code = name.sliced(1).toUInt(&isNumber, HEX);
        letter = isNumber && code > 0 && code <= QChar::LastValidCodePoint ? QString::fromUcs4(reinterpret_cast<const char32_t*>(&code), 1) : QString();
    }
    return letter;
}

}
