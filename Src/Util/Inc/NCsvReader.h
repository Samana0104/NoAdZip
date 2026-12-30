#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <QStringView>

namespace NoAdZip
{

struct NCsvReadResult
{
    bool isOk = false;
    QList<QStringList> rows;
    QString error;
};

// RFC 4180 식 CSV 읽기.
//  - 쉼표로 구분, "..." 안에서는 쉼표·줄바꿈을 그대로 쓸 수 있고 "" 는 따옴표 하나
//  - UTF-8 (BOM 있어도 됨), 줄 끝은 \n 또는 \r\n
//  - 빈 줄은 건너뛴다
class NCsvReader final
{
public:
    NCsvReader() = delete;

    static QList<QStringList> Parse(QStringView text);
    [[nodiscard]] static NCsvReadResult ReadFile(const QString& path);

    // 값 안의 \n 표기를 실제 줄바꿈으로 (한 줄 CSV 로 여러 줄 문자열을 쓰기 위해)
    static QString Unescape(const QString& value);
};

}
