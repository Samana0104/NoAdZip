#include "NDataManager.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QLocale>

#include "NCsvReader.h"

namespace NoAdZip
{

NLoadResult NDataManager::LoadLocales(const QString& directory)
{
    const QDir localeDirectory(directory);
    const QStringList files = localeDirectory.entryList({ QStringLiteral("*.csv") }, QDir::Files, QDir::Name);
    if(files.isEmpty())
    {
        return { false, QStringLiteral("No locale CSV files in %1").arg(directory) };
    }

    QStringList languages;
    QHash<QString, QHash<QString, QString>> translations;
    for(const QString& file : files)
    {
        const QString path = localeDirectory.filePath(file);
        const QString code = QFileInfo(file).completeBaseName().toLower().replace(QLatin1Char('_'), QLatin1Char('-'));
        NCsvReadResult csv = NCsvReader::ReadFile(path);
        if(!csv.isOk)
        {
            return { false, QStringLiteral("%1: %2").arg(path, csv.error) };
        }
        if(csv.rows.isEmpty() || csv.rows.takeFirst() != QStringList{ QStringLiteral("key"), QStringLiteral("value") })
        {
            return { false, QStringLiteral("%1: expected key,value header").arg(path) };
        }
        if(languages.contains(code))
        {
            return { false, QStringLiteral("%1: duplicate language %2").arg(path, code) };
        }
        QSet<QString> keys;
        for(const QStringList& row : std::as_const(csv.rows))
        {
            const QString key = row.value(0).trimmed();
            if(row.size() != 2 || key.isEmpty() || keys.contains(key))
            {
                return { false, QStringLiteral("%1: invalid or duplicate key %2").arg(path, key) };
            }
            keys.insert(key);
            if(!row.at(1).isEmpty()) // an empty value means not translated -> use the fallback language
            {
                translations[key].insert(code, NCsvReader::Unescape(row.at(1)));
            }
        }
        if(translations.value(QStringLiteral("lang.name")).value(code).isEmpty())
        {
            return { false, QStringLiteral("%1: missing lang.name").arg(path) };
        }
        languages.append(code);
    }
    {
        const std::scoped_lock lock(this->stringsMutex);
        this->availableLanguages = languages;
        this->strings = translations;
    }
    return { true, {} };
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
    // Short codes such as ko or en, and other regions such as en-GB, use the translation for the same language.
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

QString NDataManager::GetLanguageName(QStringView code) const
{
    const std::shared_lock lock(this->stringsMutex);
    const QString languageName = this->strings.value(QStringLiteral("lang.name")).value(code, code.toString());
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

QString NDataManager::GetText(QStringView key) const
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
    const QString missingKey = key.toString();
    const std::scoped_lock lock(this->missingMutex);
    if(!this->missing.contains(missingKey))
    {
        this->missing.insert(missingKey);
        qWarning().noquote() << "[NDataManager] missing text key:" << missingKey;
    }
    return missingKey;
}

bool NDataManager::Contains(QStringView key) const
{
    const std::shared_lock lock(this->stringsMutex);
    const bool hasKey = this->strings.contains(key);
    return hasKey;
}

}
