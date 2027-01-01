#include "NPackField.h"

#include "NNameDecoder.h"

namespace NoAdZip
{

QByteArray NPackField::GetDosName(const QString& name)
{
    constexpr char16_t FIRST_HANGUL = 0xAC00;
    constexpr char16_t LAST_HANGUL = 0xD7A3;
    const bool isKorean = std::ranges::any_of(name, [](QChar letter)
                                              {
                                                  return letter.unicode() >= FIRST_HANGUL && letter.unicode() <= LAST_HANGUL;
                                              });
    const std::optional<QByteArray> korean = isKorean ? NNameDecoder::Encode(name, NNameDecoder::KOREAN) : std::nullopt;
    const QByteArray bytes = korean ? *korean : name.toUtf8();
    return bytes;
}

}
