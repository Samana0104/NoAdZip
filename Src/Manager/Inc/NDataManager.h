#pragma once

#include <QHash>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QStringView>

#include "NSingleton.h"

namespace NoAdZip
{

struct NLoadResult
{
    bool isOk = false;
    QString error;
};

// App-wide data access (singleton). Currently holds the string table for all languages.
//
// String table: Res/Locale/<language-region>.csv (key,value). The file name is the language code.
// All CSV files in the folder are validated first, then swapped in at once.
//
// The table is protected by a read/write lock, so it can be used from any thread.
class NDataManager final : public QObject, public NSingleton<NDataManager>
{
    Q_OBJECT
    friend class NSingleton<NDataManager>;

public:
    // Keeps the previous table on failure.
    [[nodiscard]] NLoadResult LoadLocales(const QString& directory);
    QString ResolveLanguage(const QString& code) const;

    QStringList GetLanguages() const;                // language codes in file name order
    QString GetLanguageName(QStringView code) const; // value of the "lang.name" key (English, ...)
    QString GetLanguage() const;
    // "auto" or an empty value means the OS language. Unsupported languages use en-us, or the fallback language without it.
    void SetLanguage(const QString& code);
    QString GetFallbackLanguage() const;
    void SetFallbackLanguage(const QString& code);

    // Current language -> fallback language -> the key itself (each missing key is warned about once)
    QString GetText(QStringView key) const;
    bool Contains(QStringView key) const;

signals:
    void languageChanged(const QString& code);

private:
    NDataManager() = default;

    QString ResolveLanguageLocked(const QString& code) const;

    mutable std::shared_mutex stringsMutex;
    QStringList availableLanguages;
    QHash<QString, QHash<QString, QString>> strings; // key -> (language -> string)
    QString currentLanguage = QStringLiteral("ko-kr");
    QString fallback = QStringLiteral("ko-kr");

    mutable std::mutex missingMutex;
    mutable QSet<QString> missing;
};

// Gets the string for a key in the current language, like LOCTEXT in Unreal.
//   Text("action.open")                 -> "Open"
//   Text("main.entryCount", count)      -> fills %1, %2, ... in the value with the arguments in order
inline QString Text(QStringView key)
{
    const QString text = NDataManager::GetInstance().GetText(key);
    return text;
}

inline QString Text(const char* key)
{
    const QString text = NDataManager::GetInstance().GetText(QString::fromLatin1(key));
    return text;
}

template <typename... Args>
QString Text(const char* key, const Args&... args)
{
    QString s = Text(key);
    ((s = s.arg(args)), ...);
    return s;
}

}
