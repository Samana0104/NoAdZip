#include "NPasswordBytes.h"

#include "NArchiveError.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

NSourcePtr NPasswordBytes::Try(const QString& password, const std::function<NSourcePtr(const QByteArray&)>& open)
{
    const QByteArray utf8 = password.toUtf8();
    const std::optional<QByteArray> korean = NNameDecoder::Encode(password, NNameDecoder::KOREAN);
    NSourcePtr source;
    try
    {
        source = open(utf8);
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() != NArchiveErrorKind::WRONG_PASSWORD || !korean || *korean == utf8)
        {
            throw;
        }
        source = open(*korean);
    }
    return source;
}

}
