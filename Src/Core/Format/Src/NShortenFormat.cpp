#include "NShortenFormat.h"

#include "NByteParser.h"
#include "NFileSource.h"
#include "NShortenDecoder.h"
#include "NWaveFormat.h"

namespace NoAdZip
{

namespace
{

[[nodiscard]] NSourcePtr OpenDecoder(const NFileReaderPtr& file, quint64 skipped)
{
    NSourcePtr source = std::make_unique<NShortenDecoder>(std::make_unique<NFileSource>(file, 0, file->GetSize()));
    source->Skip(skipped);
    return source;
}

// The start of the unpacked file, with everything in front of the samples
[[nodiscard]] QByteArray ReadStart(const NFileReaderPtr& file)
{
    constexpr qsizetype MAX_SIZE = 256 * 1024;
    const NSourcePtr source = OpenDecoder(file, 0);
    QByteArray start(MAX_SIZE, '\0');
    qsizetype filled = 0;
    size_t count = 0;
    do
    {
        count = source->Read(reinterpret_cast<quint8*>(start.data()) + filled, static_cast<size_t>(MAX_SIZE - filled));
        filled += static_cast<qsizetype>(count);
    } while(count > 0 && filled < MAX_SIZE / 2);
    start.truncate(filled);
    return start;
}

}

QStringList NShortenFormat::GetSuffixes() const
{
    return { QStringLiteral("shn") };
}

bool NShortenFormat::IsMatch(const NFileReader& file) const
{
    constexpr quint8 MAX_VERSION = 3;
    const QByteArray start = file.Peek(0, NShortenDecoder::HEAD_SIZE);
    const bool isMatch = start.startsWith("ajkg") && start.size() == NShortenDecoder::HEAD_SIZE && static_cast<quint8>(start.back()) <= MAX_VERSION;
    return isMatch;
}

NAudioContent NShortenFormat::ReadContent(const NFileReaderPtr& file) const
{
    constexpr quint64 MAX_FILE_SIZE = 1ULL << 40;
    constexpr quint64 SIZE_END = 8; // of the size at the start of WAV and AIFF files, which does not count what is before it
    NAudioContent content;
    static_cast<void>(content.tags.ReadEnd(*file));
    const QByteArray start = ReadStart(file);
    const NFileReader unpacked(file, MAX_FILE_SIZE, [start](quint64 offset, quint8* out, size_t size)
                               {
                                   const quint64 available = static_cast<quint64>(start.size());
                                   const size_t count = offset < available ? static_cast<size_t>(std::min<quint64>(size, available - offset)) : 0;
                                   std::copy_n(start.constData() + std::min(offset, available), count, out);
                                   return count;
                               });
    const NWaveFormat::NHead head = NWaveFormat::ReadHead(unpacked);
    content.codec = head.codec;
    if(!head.isKnown || head.data.offset > static_cast<quint64>(start.size()))
    {
        return content;
    }
    const quint64 frameSize = head.layout.sampleSize * head.format.channels;
    const bool hasSize = head.data.offset + head.data.size < MAX_FILE_SIZE;
    const std::optional<quint64> count = hasSize ? std::optional(head.data.size / frameSize) : std::nullopt;
    NSound sound{ head.format, count, [file, layout = head.layout, skipped = head.data.offset]
                  {
                      NSourcePtr source = OpenDecoder(file, skipped);
                      if(!layout.IsUsual())
                      {
                          source = std::make_unique<NPcmSource>(std::move(source), layout);
                      }
                      return source;
                  },
                  0,
                  {},
                  {} };
    if(head.isWav && head.layout.IsUsual())
    {
        NByteParser size(start.mid(SIZE_END / 2, SIZE_END / 2));
        sound.head = start.first(static_cast<qsizetype>(head.data.offset));
        sound.hasRest = size.ReadLe32() + SIZE_END > head.data.offset + head.data.size;
    }
    content.sound = std::move(sound);
    return content;
}

}
