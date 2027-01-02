#pragma once

#include <QByteArray>

#include "NFileReader.h"
#include "NOpusDecoder.h"
#include "NSoundFiles.h"
#include "NWwiseVorbis.h"

namespace NoAdZip
{

// One sound of Wwise, a tool for sound in games. It looks like a WAV file, but has codecs of its own.
class NWwiseSound final
{
public:
    static constexpr size_t START_SIZE = 64; // what IsMatch and GetSuffix need

    // True for sounds that other programs cannot play as a WAV file. start: of the file
    [[nodiscard]] static bool IsMatch(const QByteArray& start);
    // The suffix of the file that MakeFile returns
    [[nodiscard]] static QString GetSuffix(const QByteArray& start);

    // data: the whole file. It can be only the start of a sound, which plays until the rest is loaded. Throws DAMAGED.
    explicit NWwiseSound(QByteArray data);

    [[nodiscard]] QString GetCodec() const;
    // Empty if this app cannot unpack it
    [[nodiscard]] std::optional<NSound> MakeSound() const;
    // A file that other programs can play. Vorbis and Opus only get another container. Unknown sounds come back as they are.
    [[nodiscard]] QByteArray MakeFile() const;

private:
    enum class NCodec : quint16
    {
        WHOLE_NUMBERS = 0x0001,
        SMALL_STEPS = 0x0002,
        FLOATS = 0x0003,
        OGG = 0x3040,
        OPUS = 0x3041,
        LONG_FORMAT = 0xFFFE,
        VORBIS = 0xFFFF
    };

    void ReadVorbis(const QByteArray& head, bool isLong);
    void ReadOpus(const QByteArray& head, const QByteArray& sizes);
    [[nodiscard]] QByteArray GetPacket(size_t index) const;
    [[nodiscard]] quint64 GetSkip() const;
    [[nodiscard]] NSoundFormat GetPlainFormat() const;

    QByteArray file;
    NExtent data; // the sound in the file
    quint16 codec = 0;
    unsigned channels = 0;
    quint32 rate = 0;
    quint32 byteRate = 0;
    quint16 frameSize = 0; // of one sample, or of one block
    quint16 bits = 0;

    // For packets
    std::shared_ptr<const NWwiseVorbis> vorbis;
    QByteArray opusHead; // the first packet of an Ogg file
    std::vector<NExtent> packets;
    std::vector<quint32> counts; // samples of each channel in the packets
    quint64 count = 0;           // samples of the sound
};

}
