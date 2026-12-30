#include "NRpmFormat.h"

#include "NAheadSource.h"
#include "NByteParser.h"
#include "NCpioParser.h"
#include "NFileSource.h"
#include "NStreamSplitter.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 LEAD_SIZE = 96;
constexpr quint64 HEADER_ALIGNMENT = 8;
constexpr quint32 HEADER_MAGIC = 0x8EADE801;

// Returns the position after the header that starts at offset.
quint64 SkipHeader(const NFileReader& file, quint64 offset)
{
    constexpr quint64 INTRO_SIZE = 16;
    constexpr quint64 INDEX_ENTRY_SIZE = 16;
    NByteParser parser(file.ReadBlock(offset, INTRO_SIZE));
    if(parser.ReadBe32() != HEADER_MAGIC)
    {
        ThrowDamaged();
    }
    parser.Skip(sizeof(quint32));
    const quint64 indexCount = parser.ReadBe32();
    const quint64 dataSize = parser.ReadBe32();
    return offset + INTRO_SIZE + indexCount * INDEX_ENTRY_SIZE + dataSize;
}

}

QStringList NRpmFormat::GetSuffixes() const
{
    return { QStringLiteral("rpm") };
}

bool NRpmFormat::IsMatch(const NFileReader& file) const
{
    return file.Peek(0, sizeof(quint32)) == "\xED\xAB\xEE\xDB";
}

NArchiveReaderPtr NRpmFormat::Open(const NFileReaderPtr& file) const
{
    const quint64 signatureEnd = SkipHeader(*file, LEAD_SIZE);
    const quint64 headerStart = signatureEnd + (0 - signatureEnd) % HEADER_ALIGNMENT;
    const quint64 dataStart = SkipHeader(*file, headerStart);
    if(dataStart >= file->GetSize())
    {
        ThrowDamaged();
    }
    const NPackerKind kind = NStreamPacker::Detect(file->Peek(dataStart, NStreamPacker::MAGIC_SIZE));
    const NContainer container = kind == NPackerKind::NONE ? NContainer(file, dataStart) : NContainer([file, kind, dataStart]
                                                                                                      {
                                                                                                          const quint64 size = file->GetSize() - dataStart;
                                                                                                          NSourcePtr source = NAheadSource::Wrap(NStreamSplitter::Open(kind, file, { dataStart, size }), size);
                                                                                                          return source;
                                                                                                      });
    NArchiveReaderPtr reader = NCpioParser(container).Parse();
    return reader;
}

}
