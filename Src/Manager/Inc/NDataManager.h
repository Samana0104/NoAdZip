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

// 앱 전역 데이터 창구 (싱글턴). 지금은 다국어 문자열 표를 맡는다.
//
// 문자열 표: Res/Locale/<언어-지역>.csv (key,value). 파일 이름이 언어 코드다.
// 폴더의 모든 CSV를 검증한 뒤 한 번에 교체한다.
//
// 표는 읽기/쓰기 잠금으로 보호하므로 다른 스레드에서 불러와도 된다.
class NDataManager final : public QObject, public NSingleton<NDataManager>
{
    Q_OBJECT
    friend class NSingleton<NDataManager>;

public:
    // 실패하면 이전 표를 그대로 둔다.
    [[nodiscard]] NLoadResult LoadLocales(const QString& directory);
    QString ResolveLanguage(const QString& code) const;

    QStringList GetLanguages() const;                // 파일 이름 순서의 언어 코드
    QString GetLanguageName(QStringView code) const; // "lang.name" 키 값 (한국어, English …)
    QString GetLanguage() const;
    // "auto"(또는 빈 값)면 OS 언어. 미지원 언어면 en-us, 없으면 대체 언어.
    void SetLanguage(const QString& code);
    QString GetFallbackLanguage() const;
    void SetFallbackLanguage(const QString& code);

    // 현재 언어 → 대체 언어 → 키 그대로 (빠진 키는 한 번만 경고)
    QString GetText(QStringView key) const;
    bool Contains(QStringView key) const;

signals:
    void languageChanged(const QString& code);

private:
    NDataManager() = default;

    QString ResolveLanguageLocked(const QString& code) const;

    mutable std::shared_mutex stringsMutex;
    QStringList availableLanguages;
    QHash<QString, QHash<QString, QString>> strings; // key -> (언어 -> 문자열)
    QString currentLanguage = QStringLiteral("ko-kr");
    QString fallback = QStringLiteral("ko-kr");

    mutable std::mutex missingMutex;
    mutable QSet<QString> missing;
};

// 언리얼 LOCTEXT 처럼 키로 현재 언어의 문자열을 가져온다.
//   Text("action.open")                 -> "열기" / "Open"
//   Text("main.entryCount", count)      -> 값의 %1, %2 … 에 인자를 차례로 넣는다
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
