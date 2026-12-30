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
    // For text not in the table (such as Qt's own strings), return an empty string so Qt uses the source text.
    const QString key = QString::fromUtf8(sourceText);
    const NDataManager& data = NDataManager::GetInstance();
    return data.Contains(key) ? data.GetText(key) : QString();
}

}
