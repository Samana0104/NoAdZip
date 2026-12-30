#include "NCsvTranslator.h"

#include "NDataManager.h"

namespace NoAdZip
{

bool NCsvTranslator::isEmpty() const
{
    return false;
}

QString NCsvTranslator::translate([[maybe_unused]] const char* context, const char* sourceText,
                                  [[maybe_unused]] const char* disambiguation, [[maybe_unused]] int n) const
{
    // 표에 없는 글(Qt 내장 문구 등)은 빈 문자열을 돌려주면 Qt 가 원문을 쓴다.
    const QString key = QString::fromUtf8(sourceText);
    const NDataManager& data = NDataManager::GetInstance();
    return data.Contains(key) ? data.GetText(key) : QString();
}

}
