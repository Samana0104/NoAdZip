#pragma once

#include <QDateTime>
#include <QString>

namespace NoAdZip
{

// 압축 파일 안의 항목 하나
struct NArchiveEntry
{
    QString path;    // 압축 파일 안의 경로. 구분자는 '/'
    qint64 size = 0; // 압축을 풀었을 때의 크기
    QDateTime modified;
    bool isDirectory = false;
};

}
