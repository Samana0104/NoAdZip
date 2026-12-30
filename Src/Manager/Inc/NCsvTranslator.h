#pragma once

#include <QTranslator>

namespace NoAdZip
{

// Design/*.ui 에 적은 키("action.open")를 Res/Locale 의 문자열 표(NDataManager)로 연결한다.
class NCsvTranslator final : public QTranslator
{
    Q_OBJECT
public:
    using QTranslator::QTranslator;

    [[nodiscard]] bool isEmpty() const override;
    [[nodiscard]] QString translate(const char* context, const char* sourceText, const char* disambiguation, int n) const override;
};

}
