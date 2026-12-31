#include "NCsoFormat.h"

#include "NBlockImage.h"
#include "NByteParser.h"
#include "NDiskVolumes.h"
#include "NInflateDecoder.h"
#include "NLz4Decoder.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 24;
constexpr quint32 MAX_BLOCK_SIZE = 16 * 1024 * 1024;

}

QStringList NCsoFormat::GetSuffixes() const
{
    return { QStringLiteral("cso"), QStringLiteral("zso") };
}

bool NCsoFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, HEADER_SIZE);
    bool isMatch = head.size() == HEADER_SIZE && (head.startsWith("CISO") || head.startsWith("ZISO"));
    if(isMatch)
    {
        // Images of GameCube discs have the same magic, and the size of their blocks at this place.
        NByteParser parser(head);
        parser.Skip(4);
        const quint32 headerSize = parser.ReadLe32();
        parser.Skip(8);
        const quint32 blockSize = parser.ReadLe32();
        isMatch = headerSize <= HEADER_SIZE && std::has_single_bit(blockSize) && blockSize <= MAX_BLOCK_SIZE;
    }
    return isMatch;
}

NArchiveReaderPtr NCsoFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint8 NEW_VERSION = 2;
    constexpr quint8 MAX_SHIFT = 31;
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    const bool isLz4 = header.ReadBytes(4) == "ZISO";
    header.Skip(4);
    const quint64 size = header.ReadLe64();
    const quint32 blockSize = header.ReadLe32();
    const quint8 version = header.ReadU8();
    const quint8 shift = header.ReadU8();
    const quint64 count = size / blockSize + (size % blockSize > 0 ? 1 : 0);
    if(shift > MAX_SHIFT || count > file->GetSize() / sizeof(quint32))
    {
        ThrowDamaged();
    }
    const QByteArray places = file->ReadBlock(HEADER_SIZE, (count + 1) * sizeof(quint32));
    const NFileReaderPtr disc = NBlockImage::Open(file, size, blockSize, [file, places, isLz4, size, blockSize, version, shift](quint64 index)
                                                  {
                                                      constexpr quint32 MARK = 0x80000000; // stored, or packed with LZ4 in version 2
                                                      NByteParser parser(places);
                                                      parser.Seek(index * sizeof(quint32));
                                                      const quint32 place = parser.ReadLe32();
                                                      const quint64 start = static_cast<quint64>(place & ~MARK) << shift;
                                                      const quint64 end = static_cast<quint64>(parser.ReadLe32() & ~MARK) << shift;
                                                      const size_t wanted = static_cast<size_t>(std::min<quint64>(blockSize, size - index * blockSize));
                                                      if(end < start || end - start > quint64{ blockSize } * 2 + (1ULL << shift))
                                                      {
                                                          ThrowDamaged();
                                                      }
                                                      const bool isMarked = (place & MARK) != 0;
                                                      const bool isStored = version >= NEW_VERSION ? end - start >= blockSize : isMarked;
                                                      const QByteArray packed = file->ReadBlock(start, isStored ? wanted : std::min(end, file->GetSize()) - start);
                                                      std::vector<quint8> block;
                                                      if(isStored)
                                                      {
                                                          block.assign(packed.begin(), packed.end());
                                                      }
                                                      else if(isLz4 || (version >= NEW_VERSION && isMarked))
                                                      {
                                                          block = NLz4Decoder::UnpackBlock({ reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()) }, wanted, true);
                                                      }
                                                      else
                                                      {
                                                          block.resize(wanted);
                                                          NInflateDecoder(MakeInput(std::make_unique<NMemorySource>(packed))).ReadExact(block.data(), wanted);
                                                      }
                                                      return block;
                                                  });
    NArchiveReaderPtr reader = NDiskVolumes::OpenDisk(disc, std::nullopt);
    return reader;
}

}
