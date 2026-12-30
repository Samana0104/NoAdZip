#include "NProgramFile.h"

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

}
