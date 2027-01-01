#pragma once

#include "NArchiveError.h"
#include "NArchiveWriter.h"
#include "NFileReader.h"

namespace NoAdZip
{

class NPackedReader;

struct NVideoFrames final
{
    static constexpr QLatin1StringView FRAMES{ "videoFrames" };
    static constexpr QLatin1StringView RATE{ "videoRate" };

    [[nodiscard]] static QList<NPackSlot> GetSlots();
    void AddFrame(NPackedReader& reader, const NFileReaderPtr& file, NExtent part, quint32 index) const;
    void ReadTiming(const NPackJob& job, const NPackInput& input);
    void ReadJpeg(const QByteArray& frame);
    static constexpr QLatin1StringView IVF{ "videoIvf" };
    [[nodiscard]] std::vector<quint8> PackPng(const QByteArray& frame, NPackLevel level);
    static void WriteMatroska(const NPackJob& job, const NPackInput& input, NFileWriter& out);
    static void WriteMovie(const NPackJob& job, const NPackInput& input, NFileWriter& out);

    static constexpr quint32 CHANNELS = 3;
    static constexpr quint16 DEPTH = 24;
    static constexpr quint32 MAX_FRAMES = 1'000'000;
    static constexpr quint64 MAX_FRAME_BYTES = 128ULL * 1024 * 1024;
    static constexpr QLatin1StringView TIMING{ "fps.txt" };

    static constexpr quint64 MAX_PIXELS = 4096ULL * 2160;
    static constexpr quint64 SECOND_US = 1'000'000;

    bool isJpeg = false;
    bool isPacked = false;
    bool isTopDown = false;
    quint32 width = 0;
    quint32 height = 0;
    quint32 rate = 30;
    quint32 scale = 1;

    void Check() const
    {
        constexpr quint32 MAX_SIDE = 32767;
        const quint64 interval = SECOND_US * scale;
        if(!width || !height || !rate || !scale || interval < rate || interval / rate > std::numeric_limits<quint32>::max())
        {
            ThrowDamaged();
        }
        if(width > MAX_SIDE || height > MAX_SIDE || quint64{ width } * height > MAX_PIXELS)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
    }
};

}
