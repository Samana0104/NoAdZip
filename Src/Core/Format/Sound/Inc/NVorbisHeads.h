#pragma once

#include <QByteArray>

namespace NoAdZip
{

// The packets that every Ogg file with Vorbis starts with. Games leave them out, or have a shorter form of them.
class NVorbisHeads final
{
public:
    struct NOptions
    {
        unsigned channels = 0;
        quint32 rate = 0;
        quint32 byteRate = 0; // of the packed sound, or 0
        quint8 shortBits = 0; // the sizes of the blocks are powers of two
        quint8 longBits = 0;
    };

    NVorbisHeads() = delete;

    [[nodiscard]] static std::vector<quint8> MakeHead(const NOptions& options);
    // Without any text
    [[nodiscard]] static std::vector<quint8> MakeTexts();
    [[nodiscard]] static std::vector<quint8> MakeOpusTexts();

    // Puts packets into an Ogg file. heads: the packets in front of the sound. counts: samples that each packet adds
    // end: where the sound ends, in samples
    using NGetPacket = std::function<std::vector<quint8>(size_t index)>;
    [[nodiscard]] static QByteArray MakeFile(const std::vector<std::vector<quint8>>& heads, const std::vector<quint32>& counts, quint64 end, const NGetPacket& getPacket);
};

}
