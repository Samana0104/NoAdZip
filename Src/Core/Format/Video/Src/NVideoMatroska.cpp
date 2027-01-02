#include "NVideoParts.h"

#include "NByteParser.h"
#include "NGamePack.h"
#include "NVideoFrames.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEAD = 0x1A45DFA3;
constexpr quint64 SEGMENT = 0x18538067;
constexpr quint64 TRACKS = 0x1654AE6B;
constexpr quint64 TRACK = 0xAE;
constexpr quint64 NUMBER = 0xD7;
constexpr quint64 TYPE = 0x83;
constexpr quint64 CLUSTER = 0x1F43B675;
constexpr quint64 BLOCK_GROUP = 0xA0;
constexpr quint64 BLOCK = 0xA1;
constexpr quint64 SIMPLE_BLOCK = 0xA3;
constexpr quint64 ATTACHMENTS = 0x1941A469;
constexpr quint64 ATTACHED_FILE = 0x61A7;
constexpr quint64 FILE_DATA = 0x465C;
constexpr quint64 CHAPTERS = 0x1043A770;
constexpr quint64 TAGS = 0x1254C367;
constexpr quint64 UNKNOWN = std::numeric_limits<quint64>::max();

[[nodiscard]] quint64 ReadVint(NByteParser& data, const bool isId)
{
    const quint8 first = data.ReadU8();
    if(!first)
    {
        ThrowDamaged();
    }
    const int extra = std::countl_zero(first);
    if(isId && extra >= 4)
    {
        ThrowDamaged();
    }
    const quint8 marker = 0x80 >> extra;
    quint64 value = isId ? first : first ^ marker;
    for(int index = 0; index < extra; index++)
    {
        value = (value << 8) | data.ReadU8();
    }
    if(!isId && value == (quint64{ 1 } << (7 * (extra + 1))) - 1)
    {
        value = UNKNOWN;
    }
    return value;
}

[[nodiscard]] quint64 ReadNumber(const NFileReader& file, const NExtent part)
{
    if(!part.size || part.size > sizeof(quint64))
    {
        ThrowDamaged();
    }
    quint64 value = 0;
    for(const quint8 byte : file.ReadBlock(part.offset, part.size))
    {
        value = (value << 8) | byte;
    }
    return value;
}

template <typename NVisit>
void Visit(const NFileReader& file, const NExtent parent, const NVisit& visit)
{
    constexpr quint64 MAX_HEAD = 12;
    const quint64 end = parent.offset + parent.size;
    quint64 pos = parent.offset;
    while(pos < end)
    {
        NByteParser head(file.ReadBlock(pos, std::min(MAX_HEAD, end - pos)));
        const quint64 id = ReadVint(head, true);
        quint64 size = ReadVint(head, false);
        pos += head.GetPos();
        if(size == UNKNOWN && id == CLUSTER)
        {
            continue; // recordings of browsers: the blocks are read as children of the segment
        }
        if(size == UNKNOWN && id == SEGMENT)
        {
            size = end - pos;
        }
        if(size > end - pos)
        {
            ThrowDamaged();
        }
        visit(id, NExtent{ pos, size });
        pos += size;
    }
}

// Finds where each video starts, for packs of games that only put them behind each other.
[[nodiscard]] std::vector<quint64> FindVideos(const NFileReader& file)
{
    constexpr quint64 MAX_HEAD = 12;
    std::vector<quint64> starts;
    quint64 pos = 0;
    while(pos < file.GetSize())
    {
        const QByteArray bytes = file.Peek(pos, MAX_HEAD);
        if(bytes.size() < static_cast<qsizetype>(MAX_HEAD) || (!bytes.startsWith("\x1A\x45\xDF\xA3") && !bytes.startsWith("\x18\x53\x80\x67")))
        {
            break;
        }
        NByteParser head(bytes);
        if(ReadVint(head, true) == HEAD)
        {
            starts.push_back(pos);
        }
        const quint64 size = ReadVint(head, false);
        if(size > file.GetSize() - pos - head.GetPos())
        {
            break;
        }
        pos += head.GetPos() + size;
    }
    return starts;
}

[[nodiscard]] QString ReadTrack(const NFileReader& file, const NExtent part, quint64& number, QByteArray& codec, QByteArray& config)
{
    constexpr quint64 VIDEO = 1;
    constexpr quint64 AUDIO = 2;
    constexpr quint64 SUBTITLE = 17;
    quint64 type = 0;
    Visit(file, part, [&](const quint64 id, const NExtent field)
          {
              constexpr quint64 CODEC_ID = 0x86;
              constexpr quint64 CODEC_PRIVATE = 0x63A2;
              constexpr quint64 MAX_CONFIG = 1024 * 1024;
              if(id == CODEC_ID && field.size <= 128)
              {
                  codec = file.ReadBlock(field.offset, field.size);
              }
              else if(id == CODEC_PRIVATE && field.size <= MAX_CONFIG)
              {
                  config = file.ReadBlock(field.offset, field.size);
              }
              else if(id == NUMBER)
              {
                  number = ReadNumber(file, field);
              }
              else if(id == TYPE)
              {
                  type = ReadNumber(file, field);
              }
          });
    if(!number || !type)
    {
        ThrowDamaged();
    }
    QString category = QStringLiteral("data");
    if(type == VIDEO)
    {
        category = QStringLiteral("video");
    }
    else if(type == AUDIO)
    {
        category = QStringLiteral("audio");
    }
    else if(type == SUBTITLE)
    {
        category = QStringLiteral("subtitle");
    }
    const QString name = QStringLiteral("%1-%2").arg(category).arg(number);
    return name;
}

}

NArchiveReaderPtr NVideoParts::ReadMatroska()
{
    const std::vector<quint64> starts = FindVideos(*this->file);
    if(starts.size() > 1)
    {
        constexpr size_t PROBE_SIZE = 64;
        auto videos = std::make_unique<NPackedReader>();
        for(size_t index = 0; index < starts.size(); index++)
        {
            const quint64 end = index + 1 < starts.size() ? starts[index + 1] : this->file->GetSize();
            const QString suffix = this->file->Peek(starts[index], PROBE_SIZE).contains("webm") ? QStringLiteral("webm") : QStringLiteral("mkv");
            NGamePack::AddStored(*videos, this->file, QStringLiteral("%1.%2").arg(index + 1, 5, 10, QLatin1Char('0')).arg(suffix), { starts[index], end - starts[index] });
        }
        return videos;
    }
    QHash<quint64, QString> tracks;
    constexpr qsizetype MAX_TRACKS = 127;
    quint32 attachments = 0;
    bool isSequence = false;
    bool hasLacing = false;
    NVideoFrames video;
    quint64 duration = 0;
    bool hasImages = false;
    const auto readBlock = [&](const quint64 id, const NExtent part)
    {
        if(id != SIMPLE_BLOCK && id != BLOCK)
        {
            return;
        }
        constexpr quint64 MAX_HEADER = 12;
        NByteParser header(this->file->ReadBlock(part.offset, std::min(MAX_HEADER, part.size)));
        const quint64 number = ReadVint(header, false);
        header.Skip(2); // relative time
        const quint8 flags = header.ReadU8();
        if(!tracks.contains(number))
        {
            ThrowDamaged();
        }
        // Leave lacing descriptors with the time codes in the container.
        constexpr quint8 LACING = 6;
        constexpr quint8 XIPH = 2;
        constexpr quint8 EBML = 6;
        quint64 skip = header.GetPos();
        if(flags & LACING)
        {
            hasLacing = true;
            const quint8 extra = header.ReadU8();
            skip++;
            if((flags & LACING) == XIPH)
            {
                constexpr quint64 MAX_LACE = 1024 * 1024;
                NByteParser lace(this->file->ReadBlock(part.offset + skip, std::min(MAX_LACE, part.size - skip)));
                for(quint8 index = 0; index < extra; index++)
                {
                    while(lace.ReadU8() == 0xFF)
                    {
                    }
                }
                skip += lace.GetPos();
            }
            else if((flags & LACING) == EBML)
            {
                NByteParser lace(this->file->ReadBlock(part.offset + skip, std::min<quint64>(sizeof(quint64) * extra, part.size - skip)));
                for(quint8 index = 0; index < extra; index++)
                {
                    static_cast<void>(ReadVint(lace, false));
                }
                skip += lace.GetPos();
            }
        }
        Add(tracks.value(number), part.offset + skip, part.size - skip);
    };
    const auto clusterChild = [&](const quint64 id, const NExtent part)
    {
        if(id == BLOCK_GROUP)
        {
            Visit(*this->file, part, readBlock);
        }
        else
        {
            readBlock(id, part);
        }
    };
    const auto segmentChild = [&](const quint64 id, const NExtent part)
    {
        constexpr quint64 INFO = 0x1549A966;
        constexpr quint64 WRITER = 0x5741;
        if(id == INFO)
        {
            Visit(*this->file, part, [&](const quint64 field, const NExtent value)
                  {
                      if(field == WRITER && value.size == 7)
                      {
                          isSequence = this->file->ReadBlock(value.offset, value.size) == "NoAdZip";
                      }
                  });
        }
        else if(id == TRACKS)
        {
            Visit(*this->file, part, [&](const quint64 tag, const NExtent entry)
                  {
                      if(tag == TRACK)
                      {
                          if(tracks.size() >= MAX_TRACKS)
                          {
                              throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
                          }
                          quint64 number = 0;
                          QByteArray codec;
                          QByteArray config;
                          QString name = ReadTrack(*this->file, entry, number, codec, config);
                          if(codec == "V_MJPEG" || (codec == "V_MS/VFW/FOURCC" && config.size() == 48 && config.mid(16, 4) == "ZLIB" && config.mid(44, 4) == QByteArrayLiteral("\x02\xFF\0\x03")))
                          {
                              hasImages = true;
                              video.isJpeg = codec == "V_MJPEG";
                              video.isPacked = !video.isJpeg;
                              Visit(*this->file, entry, [&](const quint64 field, const NExtent value)
                                    {
                                        constexpr quint64 DEFAULT_DURATION = 0x23E383;
                                        if(field == DEFAULT_DURATION)
                                        {
                                            duration = ReadNumber(*this->file, value);
                                        }
                                    });
                              if(video.isPacked)
                              {
                                  NByteParser bitmap(config);
                                  bitmap.Skip(4);
                                  video.width = bitmap.ReadLe32();
                                  video.height = bitmap.ReadLe32();
                              }
                          }
                          const bool isHevc = codec == "V_MPEGH/ISO/HEVC";
                          if(isHevc || codec == "V_MPEG4/ISO/AVC")
                          {
                              const QString path = name + (isHevc ? QStringLiteral(".h265") : QStringLiteral(".h264"));
                              SetNalConfig(path, config, isHevc);
                              if(this->configs.contains(path))
                              {
                                  name = path;
                              }
                          }
                          if(tracks.contains(number))
                          {
                              ThrowDamaged();
                          }
                          tracks.insert(number, name);
                      }
                  });
        }
        else if(id == CLUSTER)
        {
            Visit(*this->file, part, clusterChild);
        }
        else if(id == TAGS || id == CHAPTERS)
        {
            Add(id == TAGS ? QStringLiteral("tags") : QStringLiteral("chapters"), part.offset, part.size);
        }
        else if(id == ATTACHMENTS)
        {
            Visit(*this->file, part, [&](const quint64 tag, const NExtent entry)
                  {
                      if(tag == ATTACHED_FILE)
                      {
                          Visit(*this->file, entry, [&](const quint64 field, const NExtent data)
                                {
                                    if(field == FILE_DATA)
                                    {
                                        Add(QStringLiteral("attachment-%1").arg(++attachments), data.offset, data.size);
                                    }
                                });
                      }
                  });
        }
        else
        {
            clusterChild(id, part);
        }
    };
    Visit(*this->file, { 0, this->file->GetSize() }, [&](const quint64 id, const NExtent part)
          {
              if(id == SEGMENT)
              {
                  Visit(*this->file, part, segmentChild);
              }
          });
    if(tracks.isEmpty() || this->parts.empty())
    {
        ThrowDamaged();
    }
    constexpr quint32 SECOND_NS = 1'000'000'000;
    if(isSequence && hasImages && !hasLacing && tracks.size() == 1 && this->ids.size() == 1 && this->ids.contains(tracks.cbegin().value()) && duration && duration <= std::numeric_limits<quint32>::max())
    {
        video.rate = SECOND_NS;
        video.scale = static_cast<quint32>(duration);
        // DefaultDuration is truncated to whole nanoseconds. Recover common integer and NTSC rates.
        for(const quint32 scale : { 1U, 1001U })
        {
            const quint64 rate = (quint64{ SECOND_NS } * scale + duration / 2) / duration;
            if(rate && rate <= std::numeric_limits<quint32>::max() && quint64{ SECOND_NS } * scale / rate == duration)
            {
                video.rate = static_cast<quint32>(rate);
                video.scale = scale;
                break;
            }
        }
        if(video.isPacked)
        {
            video.Check();
        }
        auto images = std::make_unique<NPackedReader>();
        const quint32 divisor = std::gcd(video.rate, video.scale);
        NGamePack::AddText(*images, NVideoFrames::TIMING, QByteArray::number(video.rate / divisor) + '/' + QByteArray::number(video.scale / divisor) + '\n');
        quint32 index = 0;
        for(const NPart& part : this->parts)
        {
            video.AddFrame(*images, this->file, { part.offset, part.size }, ++index);
        }
        return images;
    }
    return nullptr;
}

}
