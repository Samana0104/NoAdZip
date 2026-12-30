#pragma once

#include <QTranslator>

namespace NoAdZip
{

// Connects keys written in Design/*.ui ("action.open") to the string table in Res/Locale (NDataManager).
class NCsvTranslator final : public QTranslator
{
    Q_OBJECT
public:
    using QTranslator::QTranslator;

    [[nodiscard]] bool isEmpty() const override;
    [[nodiscard]] QString translate(const char* context, const char* sourceText, const char* disambiguation, int n) const override;
};

}
