#include "NDataManager.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QLocale>

#include "NCsvReader.h"

namespace NoAdZip
{

bool NDataManager::LoadLocales(const QString& directory, QString* error)
{
    const QDir localeDirectory(directory);
    const QStringList files = localeDirectory.entryList({ QStringLiteral("*.csv") }, QDir::Files, QDir::Name);
    auto fail = [error](const QString& message)
    {
        if(error)
        {
            *error = message;
        }
    };
    if(files.isEmpty())
    {
        fail(QStringLiteral("No locale CSV files in %1").arg(directory));
        return false;
    }

    QStringList languages;
    QHash<QString, QHash<QString, QString>> translations;
    for(const QString& file : files)
    {
        const QString path = localeDirectory.filePath(file);
        const QString code = QFileInfo(file).completeBaseName().toLower().replace(QLatin1Char('_'), QLatin1Char('-'));
        QList<QStringList> rows;
        QString readError;
        if(!NCsvReader::ReadFile(path, &rows, &readError))
        {
            fail(QStringLiteral("%1: %2").arg(path, readError));
            return false;
        }
        if(rows.isEmpty() || rows.takeFirst() != QStringList{ QStringLiteral("key"), QStringLiteral("value") })
        {
            fail(QStringLiteral("%1: expected key,value header").arg(path));
            return false;
        }
        if(languages.contains(code))
        {
            fail(QStringLiteral("%1: duplicate language %2").arg(path, code));
            return false;
        }
        QSet<QString> keys;
        for(const QStringList& row : std::as_const(rows))
        {
            const QString key = row.value(0).trimmed();
            if(row.size() != 2 || key.isEmpty() || keys.contains(key))
            {
                fail(QStringLiteral("%1: invalid or duplicate key %2").arg(path, key));
                return false;
            }
            keys.insert(key);
            if(!row.at(1).isEmpty()) // 빈 값은 번역 안 됨 → 대체 언어로
            {
                translations[key].insert(code, NCsvReader::Unescape(row.at(1)));
            }
        }
        if(translations.value(QStringLiteral("lang.name")).value(code).isEmpty())
        {
            fail(QStringLiteral("%1: missing lang.name").arg(path));
            return false;
        }
        languages.append(code);
    }
    {
        const std::scoped_lock lock(this->stringsMutex);
        this->availableLanguages = languages;
        this->strings = translations;
    }
    if(error)
    {
        error->clear();
    }
    return true;
}

QString NDataManager::ResolveLanguage(const QString& code) const
{
    const std::shared_lock lock(this->stringsMutex);
    const QString resolved = ResolveLanguageLocked(code);
    return resolved;
}

QString NDataManager::ResolveLanguageLocked(const QString& code) const
{
    QString resolved = code.trimmed().toLower().replace(QLatin1Char('_'), QLatin1Char('-'));
    if(resolved.isEmpty() || resolved == QLatin1String("auto"))
    {
        resolved = QLocale::system().name().toLower().replace(QLatin1Char('_'), QLatin1Char('-'));
    }
    if(this->availableLanguages.contains(resolved))
    {
        return resolved;
    }
    // 기존 ko/en 설정과 en-GB 같은 다른 지역도 같은 언어의 번역을 사용한다.
    const QString prefix = resolved.section(QLatin1Char('-'), 0, 0) + QLatin1Char('-');
    for(const QString& available : this->availableLanguages)
    {
        if(available.startsWith(prefix))
        {
            return available;
        }
    }
    return this->availableLanguages.contains(QStringLiteral("en-us")) ? QStringLiteral("en-us") : this->fallback;
}

QStringList NDataManager::GetLanguages() const
{
    const std::shared_lock lock(this->stringsMutex);
    return this->availableLanguages;
}

QString NDataManager::GetLanguageName(const QString& code) const
{
    const std::shared_lock lock(this->stringsMutex);
    const QString languageName = this->strings.value(QStringLiteral("lang.name")).value(code, code);
    return languageName;
}

QString NDataManager::GetLanguage() const
{
    const std::shared_lock lock(this->stringsMutex);
    return this->currentLanguage;
}

void NDataManager::SetLanguage(const QString& code)
{
    QString resolved;
    {
        const std::scoped_lock lock(this->stringsMutex);
        resolved = ResolveLanguageLocked(code);
        if(resolved == this->currentLanguage)
        {
            return;
        }
        this->currentLanguage = resolved;
    }
    emit languageChanged(resolved);
}

QString NDataManager::GetFallbackLanguage() const
{
    const std::shared_lock lock(this->stringsMutex);
    return this->fallback;
}

void NDataManager::SetFallbackLanguage(const QString& code)
{
    const std::scoped_lock lock(this->stringsMutex);
    this->fallback = ResolveLanguageLocked(code);
}

QString NDataManager::GetText(const QString& key) const
{
    {
        const std::shared_lock lock(this->stringsMutex);
        const auto it = this->strings.constFind(key);
        if(it != this->strings.cend())
        {
            auto value = it->constFind(this->currentLanguage);
            if(value == it->cend())
            {
                value = it->constFind(this->fallback);
            }
            if(value != it->cend())
            {
                const QString text = value.value();
                return text;
            }
        }
    }
    const std::scoped_lock lock(this->missingMutex);
    if(!this->missing.contains(key))
    {
        this->missing.insert(key);
        qWarning().noquote() << "[NDataManager] missing text key:" << key;
    }
    return key;
}

bool NDataManager::Contains(const QString& key) const
{
    const std::shared_lock lock(this->stringsMutex);
    const bool hasKey = this->strings.contains(key);
    return hasKey;
}

}
