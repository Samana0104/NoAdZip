#include "NCabFolder.h"

#include "NCabBlockSource.h"
#include "NLzxSource.h"
#include "NMszipDecoder.h"
#include "NQuantumDecoder.h"

namespace NoAdZip
{

NSourcePtr NCabFolder::Open(const NFileReaderPtr& file, const std::shared_ptr<const NCabFolder>& folder)
{
    constexpr quint16 KIND_NONE = 0;
    constexpr quint16 KIND_MSZIP = 1;
    constexpr quint16 KIND_LZX = 3;

    if(folder->isIncomplete && folder->segments.empty())
    {
        throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME, QStringLiteral("cab"));
    }
    NSourcePtr source = std::make_unique<NCabBlockSource>(file, folder);
    switch(folder->method & KIND_MASK)
    {
    case KIND_NONE:
        break;
    case KIND_MSZIP:
        source = std::make_unique<NMszipDecoder>(MakeInput(std::move(source)));
        break;
    case KIND_LZX:
        source = std::make_unique<NLzxSource>(MakeInput(std::move(source)), NLzxStyle{ (folder->method >> 8) & 0x1FU, false }, folder->size);
        break;
    case KIND_QUANTUM:
        source = std::make_unique<NQuantumDecoder>(MakeInput(std::move(source)), (folder->method >> 8) & 0x1FU, folder->size);
        break;
    default:
        ThrowUnsupported(QStringLiteral("cab"));
    }
    return source;
}

}
