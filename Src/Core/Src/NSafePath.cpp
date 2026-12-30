#include "NSafePath.h"

#include <QDir>
#include <QFileInfo>
#include <QStringList>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace NoAdZip
{

namespace
{

#ifdef Q_OS_WIN
constexpr bool IS_WINDOWS = true;
#else
constexpr bool IS_WINDOWS = false;
#endif

constexpr QLatin1Char SEPARATOR{ '/' };
constexpr QLatin1Char REPLACEMENT{ '_' };
constexpr char16_t FIRST_PRINTABLE = 0x20;

// Names of devices, which Windows does not allow for files, even with an extension
bool IsDeviceName(const QString& name)
{
    static const QStringList DEVICES{
        QStringLiteral("CON"), QStringLiteral("PRN"), QStringLiteral("AUX"), QStringLiteral("NUL"), QStringLiteral("CONIN$"), QStringLiteral("CONOUT$")
    };
    const QString base = name.section(QLatin1Char('.'), 0, 0).trimmed().toUpper();
    const bool isPort = base.size() == 4 && (base.startsWith(QLatin1StringView("COM")) || base.startsWith(QLatin1StringView("LPT"))) && base.at(3) != QLatin1Char('0') && base.at(3).isDigit();
    return isPort || DEVICES.contains(base);
}

QString CleanName(QString name)
{
    for(QChar& letter : name)
    {
        const bool isForbidden = letter.unicode() < FIRST_PRINTABLE || (IS_WINDOWS && QLatin1StringView("<>:\"|?*").contains(letter));
        if(isForbidden)
        {
            letter = REPLACEMENT;
        }
    }
    if(IS_WINDOWS)
    {
        // Windows silently drops dots and spaces at the end of a name.
        if(name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')))
        {
            name.back() = REPLACEMENT;
        }
        if(IsDeviceName(name))
        {
            name.prepend(REPLACEMENT);
        }
    }
    return name;
}

}

std::optional<QString> NSafePath::Clean(const QString& path)
{
    QString normalized = path;
    if(IS_WINDOWS)
    {
        normalized.replace(QLatin1Char('\\'), SEPARATOR);
        const bool hasDrive = normalized.size() >= 2 && normalized.at(0).isLetter() && normalized.at(1) == QLatin1Char(':');
        if(hasDrive)
        {
            return std::nullopt;
        }
    }
    if(normalized.startsWith(SEPARATOR))
    {
        return std::nullopt;
    }

    QStringList names;
    const QStringList parts = normalized.split(SEPARATOR, Qt::SkipEmptyParts);
    for(const QString& part : parts)
    {
        if(part == QLatin1StringView(".."))
        {
            return std::nullopt;
        }
        if(part != QLatin1StringView("."))
        {
            names << CleanName(part);
        }
    }
    const QString cleaned = names.join(SEPARATOR);
    return cleaned;
}

bool NSafePath::IsLinkInside(const QString& linkPath, const QString& target)
{
    QString normalized = target;
    if(IS_WINDOWS)
    {
        normalized.replace(QLatin1Char('\\'), SEPARATOR);
        if(normalized.contains(QLatin1Char(':')))
        {
            return false;
        }
    }
    if(normalized.isEmpty() || normalized.startsWith(SEPARATOR))
    {
        return false;
    }

    // ".." is allowed only at the start. Later it could pass through another link and end up somewhere else.
    qsizetype depth = linkPath.count(SEPARATOR);
    bool isAtStart = true;
    const QStringList parts = normalized.split(SEPARATOR, Qt::SkipEmptyParts);
    for(const QString& part : parts)
    {
        if(part == QLatin1StringView(".."))
        {
            depth--;
            if(!isAtStart || depth < 0)
            {
                return false;
            }
        }
        else if(part != QLatin1StringView("."))
        {
            isAtStart = false;
        }
    }
    return true;
}

QString NSafePath::GetRealPath(const QString& path)
{
    QString realPath = QFileInfo(path).canonicalFilePath();
#ifdef Q_OS_WIN
    const auto closeHandle = [](HANDLE handle)
    {
        CloseHandle(handle);
    };
    const QString nativePath = QDir::toNativeSeparators(realPath);
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(nativePath.utf16()), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if(!realPath.isEmpty() && handle != INVALID_HANDLE_VALUE)
    {
        const std::unique_ptr<void, decltype(closeHandle)> closer(handle, closeHandle);
        constexpr DWORD MAX_LENGTH = 32768;
        std::vector<wchar_t> buffer(MAX_LENGTH);
        const DWORD length = GetFinalPathNameByHandleW(handle, buffer.data(), MAX_LENGTH, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if(length > 0 && length < MAX_LENGTH)
        {
            realPath = QDir::fromNativeSeparators(QString::fromWCharArray(buffer.data(), static_cast<qsizetype>(length)));
            // "//?/UNC/server/share" and "//?/C:/folder"
            if(realPath.startsWith(QLatin1StringView("//?/UNC/")))
            {
                realPath.replace(0, 7, QStringLiteral("/"));
            }
            else if(realPath.startsWith(QLatin1StringView("//?/")))
            {
                realPath.remove(0, 4);
            }
        }
    }
#endif
    return realPath;
}

}
