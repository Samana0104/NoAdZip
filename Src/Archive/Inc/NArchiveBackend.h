#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include "NArchiveEntry.h"

namespace NoAdZip
{

struct NListResult
{
    bool isOk = false;
    QList<NArchiveEntry> entries;
    QString error; // 실패 이유 (사용자에게 그대로 보여 준다)
};

struct NExtractResult
{
    bool isOk = false;
    QString error;
};

// 진행 상황을 알린다. false 를 돌려주면 취소된 것이므로 바로 멈추고 isOk = false 로 끝낸다.
using NProgressCallback = std::function<bool(qint64 doneBytes, qint64 totalBytes)>;

// 압축 라이브러리별 어댑터. 새 형식을 붙이려면 이걸 구현해서 NApplication::RegisterBackends 에서 등록한다.
//
// List 와 Extract 는 작업 스레드에서 불린다. 끝날 때까지 기다려도 되지만 화면을 건드리거나 예외를 던지면 안 된다.
class NArchiveBackend
{
public:
    NArchiveBackend() = default;
    virtual ~NArchiveBackend() = default;
    NArchiveBackend(const NArchiveBackend&) = delete;
    NArchiveBackend& operator=(const NArchiveBackend&) = delete;

    // 점을 뺀 소문자 확장자: "zip", "7z", "tar.gz"
    [[nodiscard]] virtual QStringList GetSuffixes() const = 0;
    [[nodiscard]] virtual NListResult List(const QString& archivePath) const = 0;
    // 항목 경로를 믿지 않는다. "../" 나 절대 경로로 targetDir 밖에 쓰려는 항목은 풀지 않아야 한다.
    [[nodiscard]] virtual NExtractResult Extract(const QString& archivePath, const QString& targetDir,
                                                 const NProgressCallback& onProgress) const = 0;
};

}
