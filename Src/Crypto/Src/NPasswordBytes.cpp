#include "NPasswordBytes.h"

#include "NArchiveError.h"
#include "NCrc32.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

NSourcePtr NPasswordBytes::Try(const QString& password, quint64 size, std::optional<quint32> crc, const NOpen& open)
{
    const QByteArray utf8 = password.toUtf8();
    const std::optional<QByteArray> korean = NNameDecoder::Encode(password, NNameDecoder::KOREAN);
    // The old encryption checks a single byte, so one of 256 wrong passwords passes. If both can be right, the data decides.
    const bool isKorean = korean && *korean != utf8 && IsRight(*korean, size, crc, open, false) && !IsRight(utf8, size, crc, open, true);
    NSourcePtr source = open(isKorean ? *korean : utf8);
    return source;
}

bool NPasswordBytes::IsRight(const QByteArray& password, quint64 size, std::optional<quint32> crc, const NOpen& open, bool isComplete)
{
    constexpr size_t STEP = 64 * 1024;
    bool isRight = true;
    try
    {
        const NSourcePtr source = open(password);
        if(isComplete)
        {
            std::vector<quint8> buffer(STEP);
            quint32 realCrc = 0;
            for(quint64 left = size; left > 0;)
            {
                const size_t count = static_cast<size_t>(std::min<quint64>(left, buffer.size()));
                source->ReadExact(buffer.data(), count);
                realCrc = NCrc32::Update(realCrc, buffer.data(), count);
                left -= count;
            }
            isRight = realCrc == crc.value_or(realCrc);
        }
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() == NArchiveErrorKind::READ_FAILED || error.GetKind() == NArchiveErrorKind::CANCELED)
        {
            throw;
        }
        isRight = false;
    }
    return isRight;
}

}
