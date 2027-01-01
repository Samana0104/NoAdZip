#include "NArFormat.h"

#include "NFileSource.h"
#include "NNameDecoder.h"
#include "NPackedReader.h"
#include "NTimeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAGIC_SIZE = 8;
constexpr quint64 HEADER_SIZE = 60;

QByteArray GetMagic()
{
    return QByteArrayLiteral("!<arch>\n");
}

quint64 ToNumber(const QByteArray& field)
{
    bool isOk = false;
    const QByteArray digits = field.trimmed();
    const quint64 value = digits.toULongLong(&isOk);
    if(!isOk && !digits.isEmpty())
    {
        ThrowDamaged();
    }
    return value;
}

}

QStringList NArFormat::GetSuffixes() const
{
    return { QStringLiteral("deb"), QStringLiteral("ar"), QStringLiteral("a"), QStringLiteral("lib") };
}

bool NArFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, MAGIC_SIZE) == GetMagic();
    return isMatch;
}

NArchiveReaderPtr NArFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    QByteArray longNames; // the names of GNU ar that are longer than 15 letters
    quint64 offset = MAGIC_SIZE;
    while(offset + HEADER_SIZE <= file->GetSize())
    {
        const QByteArray header = file->ReadBlock(offset, HEADER_SIZE);
        if(!header.endsWith("`\n"))
        {
            ThrowDamaged();
        }
        offset += HEADER_SIZE;
        QByteArray name = header.first(16).trimmed();
        quint64 size = ToNumber(header.mid(48, 10));
        const quint64 next = offset + size + size % 2;
        if(size > file->GetSize() - offset)
        {
            ThrowDamaged();
        }

        const bool isBsdName = name.startsWith("#1/");
        if(name == "//")
        {
            longNames = file->ReadBlock(offset, size);
        }
        else if(isBsdName)
        {
            const quint64 nameSize = ToNumber(name.mid(3));
            if(nameSize > size)
            {
                ThrowDamaged();
            }
            name = file->ReadBlock(offset, nameSize);
            name.truncate(name.indexOf('\0') < 0 ? name.size() : name.indexOf('\0'));
            offset += nameSize;
            size -= nameSize;
        }
        else if(name.size() > 1 && name.startsWith('/') && name != "/SYM64/")
        {
            const quint64 position = ToNumber(name.mid(1));
            if(position >= static_cast<quint64>(longNames.size()))
            {
                ThrowDamaged();
            }
            name = longNames.mid(static_cast<qsizetype>(position));
            name = name.first(static_cast<qsizetype>(qstrnlen(name.constData(), static_cast<size_t>(name.size())))); // as on Windows
            name.truncate(name.indexOf('\n') < 0 ? name.size() : name.indexOf('\n'));
        }
        if(name.size() > 1 && name.endsWith('/') && name != "//" && name != "/SYM64/")
        {
            name.chop(1);
        }

        // The symbol tables for the linker are not files.
        const bool isTable = name == "/" || name == "//" || name == "/SYM64/" || name.startsWith("__.SYMDEF");
        if(!isTable)
        {
            NArchiveEntry entry;
            entry.path = NNameDecoder::Decode(name);
            entry.size = static_cast<qint64>(size);
            entry.modified = NTimeDecoder::FromUnix(static_cast<qint64>(ToNumber(header.mid(16, 12))));
            reader->AddFile(std::move(entry), size, std::nullopt, [file, offset, size]
                            {
                                NSourcePtr source = std::make_unique<NFileSource>(file, offset, size);
                                return source;
                            });
        }
        offset = next;
    }
    return reader;
}

}
