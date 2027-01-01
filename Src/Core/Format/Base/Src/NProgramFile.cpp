#include "NProgramFile.h"

#include "NFileSource.h"

namespace NoAdZip
{

bool NProgramFile::IsProgram(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, sizeof(quint32));
    const bool isWindows = head.startsWith("MZ");
    const bool isUnix = head == "\x7F"
                                "ELF" ||
                        head.startsWith("#!");
    const bool isMac = head == "\xCF\xFA\xED\xFE" || head == "\xCE\xFA\xED\xFE" || head == "\xCA\xFE\xBA\xBE";
    const bool isModule = file.GetPath().endsWith(QStringLiteral(".sfx"), Qt::CaseInsensitive);
    return isWindows || isUnix || isMac || isModule;
}

std::optional<quint64> NProgramFile::FindArchive(const NFileReader& file, const QByteArray& magic, const std::function<bool(quint64)>& isValid)
{
    constexpr size_t SEARCH_SIZE = 4 * 1024 * 1024; // the code is always smaller than this
    if(!IsProgram(file))
    {
        return std::nullopt;
    }
    const QByteArray data = file.Peek(0, SEARCH_SIZE);
    for(qsizetype pos = data.indexOf(magic); pos >= 0; pos = data.indexOf(magic, pos + 1))
    {
        if(isValid(static_cast<quint64>(pos)))
        {
            return static_cast<quint64>(pos);
        }
    }
    return std::nullopt;
}

void NProgramFile::AddPart(NPackedReader& reader, const NFileReaderPtr& file, const QString& path, const NExtent& data)
{
    if(data.offset > file->GetSize() || data.size > file->GetSize() - data.offset)
    {
        ThrowDamaged();
    }
    NArchiveEntry entry;
    entry.path = path;
    entry.size = static_cast<qint64>(data.size);
    reader.AddFile(std::move(entry), data.size, std::nullopt, [file, data]
                   {
                       NSourcePtr source = std::make_unique<NFileSource>(file, data.offset, data.size);
                       return source;
                   });
}

void NProgramFile::AddTail(NPackedReader& reader, const NFileReaderPtr& file, quint64 end)
{
    if(end < file->GetSize())
    {
        const NExtent data{ end, file->GetSize() - end };
        AddPart(reader, file, QStringLiteral("appended-data.") + GuessSuffix(*file, data), data);
    }
}

QString NProgramFile::CleanName(QString name)
{
    name.replace(QLatin1Char('/'), QLatin1Char('_')).replace(QLatin1Char('\\'), QLatin1Char('_'));
    return name;
}

QString NProgramFile::GuessSuffix(const NFileReader& file, const NExtent& data)
{
    constexpr quint64 HEAD_SIZE = 16;
    const QString suffix = GuessSuffix(file.Peek(data.offset, std::min(data.size, HEAD_SIZE)));
    return suffix;
}

QString NProgramFile::GuessSuffix(const QByteArray& head)
{
    struct NMagic
    {
        qsizetype offset;
        QByteArrayView bytes;
        QLatin1StringView suffix;
    };
    static constexpr std::array MAGICS{
        NMagic{ 0, "\x89PNG", QLatin1StringView("png") },
        NMagic{ 0, "\xFF\xD8\xFF", QLatin1StringView("jpg") },
        NMagic{ 0, "GIF8", QLatin1StringView("gif") },
        NMagic{ 8, "WAVE", QLatin1StringView("wav") },
        NMagic{ 8, "AVI ", QLatin1StringView("avi") },
        NMagic{ 8, "WEBP", QLatin1StringView("webp") },
        NMagic{ 8, "ACON", QLatin1StringView("ani") },
        NMagic{ 0, "OggS", QLatin1StringView("ogg") },
        NMagic{ 0, "ID3", QLatin1StringView("mp3") },
        NMagic{ 0, "PK\x03\x04", QLatin1StringView("zip") },
        NMagic{ 0, "7z\xBC\xAF", QLatin1StringView("7z") },
        NMagic{ 0, "MSCF", QLatin1StringView("cab") },
        NMagic{ 0, "\x1F\x8B\x08", QLatin1StringView("gz") },
        NMagic{ 0, "%PDF", QLatin1StringView("pdf") },
        NMagic{ 0, "OTTO", QLatin1StringView("otf") },
        NMagic{ 0, "{\\rtf", QLatin1StringView("rtf") },
        NMagic{ 0, "TPF0", QLatin1StringView("dfm") },
        NMagic{ 0, "<?xml", QLatin1StringView("xml") },
        NMagic{ 0, "\xEF\xBB\xBF<?xml", QLatin1StringView("xml") },
        NMagic{ 0, "<svg", QLatin1StringView("svg") },
        NMagic{ 0, "DDS ", QLatin1StringView("dds") },
        NMagic{ 0, "\xABKTX 20", QLatin1StringView("ktx2") },
        NMagic{ 0, "\xABKTX 11", QLatin1StringView("ktx") },
        NMagic{ 4, "ftypavif", QLatin1StringView("avif") },
        NMagic{ 0, "8BPS", QLatin1StringView("psd") },
        NMagic{ 0, "#?RADIANCE", QLatin1StringView("hdr") },
        NMagic{ 0, "\x76\x2F\x31\x01", QLatin1StringView("exr") },
        NMagic{ 0, "II*", QLatin1StringView("tif") },
        NMagic{ 0, QByteArrayView("MM\0*", 4), QLatin1StringView("tif") },
        NMagic{ 0, "MZ", QLatin1StringView("exe") },
    };
    const auto magic = std::ranges::find_if(MAGICS, [&head](const NMagic& candidate)
                                            {
                                                return head.size() >= candidate.offset && QByteArrayView(head).sliced(candidate.offset).startsWith(candidate.bytes);
                                            });
    QString suffix = QStringLiteral("bin");
    if(magic != MAGICS.end())
    {
        suffix = magic->suffix;
    }
    else if(head.startsWith(QByteArrayLiteral("\x00\x01\x00\x00\x00")))
    {
        suffix = QStringLiteral("ttf");
    }
    return suffix;
}

}
