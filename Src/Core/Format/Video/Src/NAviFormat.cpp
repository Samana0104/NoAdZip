#include "NAviFormat.h"

#include "NGamePack.h"
#include "NVideoFrames.h"
#include "NVideoParts.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 CHUNK_HEADER = 8;

struct NStream final
{
    NVideoFrames video;
    quint32 count = 0;
};

// Each child is bounded by its list, including the padding to an even offset.
template <typename NVisit>
void Visit(const NFileReader& file, const NExtent parent, const NVisit& visit)
{
    quint64 pos = parent.offset;
    const quint64 end = pos + parent.size;
    while(pos < end)
    {
        if(end - pos < CHUNK_HEADER)
        {
            ThrowDamaged();
        }
        NByteParser head(file.ReadBlock(pos, CHUNK_HEADER));
        QByteArray kind = head.ReadBytes(4);
        const quint64 size = head.ReadLe32();
        pos += CHUNK_HEADER;
        if(size + (size & 1) > end - pos)
        {
            ThrowDamaged();
        }
        if(kind == "LIST")
        {
            if(size < 4)
            {
                ThrowDamaged();
            }
            kind += file.ReadBlock(pos, 4);
            visit(kind, NExtent{ pos + 4, size - 4 });
        }
        else
        {
            visit(kind, NExtent{ pos, size });
        }
        pos += size + (size & 1);
    }
}

[[nodiscard]] NStream ReadStream(const NFileReader& file, const NExtent list)
{
    constexpr quint64 STREAM_SIZE = 56;
    constexpr quint64 BITMAP_SIZE = 40;
    constexpr quint64 CONFIG_SIZE = 8;
    QByteArray header;
    QByteArray bitmap;
    Visit(file, list, [&](const QByteArray& kind, const NExtent part)
          {
              if(kind == "strh")
              {
                  header = file.ReadBlock(part.offset, std::min(part.size, STREAM_SIZE));
              }
              else if(kind == "strf")
              {
                  bitmap = file.ReadBlock(part.offset, std::min(part.size, BITMAP_SIZE + CONFIG_SIZE));
              }
          });
    NStream stream;
    NByteParser info(header);
    if(info.ReadBytes(4) != "vids")
    {
        ThrowUnsupported(QStringLiteral("AVI stream"));
    }
    info.Skip(16);
    stream.video.scale = info.ReadLe32();
    stream.video.rate = info.ReadLe32();
    info.Skip(4);
    stream.count = info.ReadLe32();

    NByteParser format(bitmap);
    if(format.ReadLe32() < BITMAP_SIZE)
    {
        ThrowDamaged();
    }
    stream.video.width = format.ReadLe32();
    const quint32 height = format.ReadLe32();
    stream.video.isTopDown = height > std::numeric_limits<qint32>::max();
    stream.video.height = stream.video.isTopDown ? 0U - height : height;
    stream.video.Check();
    if(format.ReadLe16() != 1 || format.ReadLe16() != NVideoFrames::DEPTH)
    {
        ThrowUnsupported(QStringLiteral("AVI pixel format"));
    }
    const QByteArray codec = format.ReadBytes(4);
    stream.video.isJpeg = codec == "MJPG";
    stream.video.isPacked = codec == "ZLIB";
    if(stream.video.isPacked)
    {
        // LCL RGB24, one zlib stream, no prediction or split blocks.
        if(bitmap.size() != BITMAP_SIZE + CONFIG_SIZE || bitmap[44] != 2 || bitmap[46] != 0 || bitmap[47] != 3)
        {
            ThrowUnsupported(QStringLiteral("AVI ZLIB"));
        }
    }
    else if(!stream.video.isJpeg && codec != QByteArray(4, 0))
    {
        ThrowUnsupported(QString::fromLatin1(codec));
    }
    return stream;
}

}

QStringList NAviFormat::GetSuffixes() const
{
    return { QStringLiteral("avi") };
}

bool NAviFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, 12);
    return head.startsWith("RIFF") && head.mid(8) == "AVI ";
}

[[nodiscard]] static NArchiveReaderPtr OpenFrames(const NFileReaderPtr& file)
{
    NByteParser riff(file->ReadBlock(0, 12));
    riff.Skip(4);
    const quint64 size = riff.ReadLe32();
    if(size < 4 || size + CHUNK_HEADER > file->GetSize())
    {
        ThrowDamaged();
    }
    if(size + CHUNK_HEADER != file->GetSize())
    {
        ThrowUnsupported(QStringLiteral("AVI segments"));
    }
    NExtent media;
    std::optional<NStream> stream;
    Visit(*file, { 12, size - 4 }, [&](const QByteArray& kind, const NExtent part)
          {
              if(kind == "LISThdrl")
              {
                  Visit(*file, part, [&](const QByteArray& name, const NExtent child)
                        {
                            if(name == "LISTstrl")
                            {
                                if(stream)
                                {
                                    ThrowUnsupported(QStringLiteral("AVI multiple streams"));
                                }
                                stream = ReadStream(*file, child);
                            }
                        });
              }
              else if(kind == "LISTmovi")
              {
                  if(media.offset)
                  {
                      ThrowUnsupported(QStringLiteral("AVI segments"));
                  }
                  media = part;
              }
          });
    if(!stream || !media.offset)
    {
        ThrowDamaged();
    }

    auto reader = std::make_unique<NPackedReader>();
    const NVideoFrames& video = stream->video;
    NGamePack::AddText(*reader, NVideoFrames::TIMING, QByteArray::number(video.rate) + '/' + QByteArray::number(video.scale) + '\n');
    quint32 count = 0;
    const auto addFrame = [&](const QByteArray& kind, const NExtent part)
    {
        if(kind == "JUNK" || kind == "ix00")
        {
            return;
        }
        if((kind != "00dc" && kind != "00db") || !part.size)
        {
            ThrowUnsupported(QStringLiteral("AVI frame"));
        }
        if(++count > NVideoFrames::MAX_FRAMES || part.size > NVideoFrames::MAX_FRAME_BYTES)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        stream->video.AddFrame(*reader, file, part, count);
    };
    Visit(*file, media, [&](const QByteArray& kind, const NExtent part)
          {
              if(kind == "LISTrec ")
              {
                  Visit(*file, part, addFrame);
              }
              else
              {
                  addFrame(kind, part);
              }
          });
    if(!count || count != stream->count)
    {
        ThrowDamaged();
    }
    return reader;
}

NArchiveReaderPtr NAviFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader;
    try
    {
        reader = OpenFrames(file);
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() != NArchiveErrorKind::UNSUPPORTED)
        {
            throw;
        }
        // Compressed streams, interleaved audio, and OpenDML continuation segments.
        NVideoParts parts(file);
        const auto add = [&](const QByteArray& tag, const NExtent block)
        {
            if(tag.size() != 4 || tag[0] < '0' || tag[0] > '9' || tag[1] < '0' || tag[1] > '9')
            {
                return;
            }
            const QString type = tag.endsWith("wb") ? QStringLiteral("audio") : tag.endsWith("tx") ? QStringLiteral("subtitle")
                                                                                                   : QStringLiteral("video");
            parts.Add(QStringLiteral("%1-%2").arg(type, QString::fromLatin1(tag.left(2))), block.offset, block.size);
        };
        quint64 pos = 0;
        while(pos < file->GetSize())
        {
            const QByteArray start = file->Peek(pos, 12);
            if(pos && !start.startsWith("RIFF"))
            {
                break; // whatever was put behind the movie stays in the container
            }
            NByteParser head(start);
            if(head.ReadBytes(4) != "RIFF")
            {
                ThrowDamaged();
            }
            const quint64 size = head.ReadLe32();
            if(size < 4 || size + CHUNK_HEADER > file->GetSize() - pos || head.ReadBytes(4) != (pos ? "AVIX" : "AVI "))
            {
                ThrowDamaged();
            }
            Visit(*file, { pos + 12, size - 4 }, [&](const QByteArray& name, const NExtent list)
                  {
                      if(name == "LISTmovi")
                      {
                          Visit(*file, list, [&](const QByteArray& tag, const NExtent block)
                                {
                                    if(tag == "LISTrec ")
                                    {
                                        Visit(*file, block, add);
                                    }
                                    else
                                    {
                                        add(tag, block);
                                    }
                                });
                      }
                  });
            pos += CHUNK_HEADER + size;
        }
        reader = parts.Finish(NVideoKind::AVI);
    }
    return reader;
}

}
