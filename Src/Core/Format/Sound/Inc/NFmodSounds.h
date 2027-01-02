#pragma once

#include "NByteParser.h"
#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// A list of sounds from FMOD, a library for sound in games (fsb). Games also put it into other files.
class NFmodSounds final
{
public:
    static constexpr QLatin1StringView MARK{ "FSB5" };

    // offset: where the list starts. Throws DAMAGED, or UNSUPPORTED.
    NFmodSounds(NFileReaderPtr file, quint64 offset);

    // Where the list ends
    [[nodiscard]] quint64 GetEnd() const;
    [[nodiscard]] size_t GetCount() const;
    // Adds all sounds in a form that other programs can play. folder: empty, or with / at the end
    static void Add(NPackedReader& reader, const std::shared_ptr<const NFmodSounds>& sounds, const QString& folder);
    // For a list with one sound
    [[nodiscard]] QString GetSuffix() const;
    [[nodiscard]] QByteArray MakeFile(size_t index) const;

private:
    enum class NCodec : quint32
    {
        PCM8 = 1,
        PCM16 = 2,
        PCM24 = 3,
        PCM32 = 4,
        FLOATS = 5,
        GAMECUBE = 6,
        SMALL_STEPS = 7,
        PLAYSTATION = 8,
        VITA = 9,
        XMA = 10,
        MPEG = 11,
        CELT = 12,
        ATRAC9 = 13,
        XWMA = 14,
        VORBIS = 15,
        FADPCM = 16,
        OPUS = 17
    };
    struct NSoundItem
    {
        QString name;
        quint32 rate = 0;
        unsigned channels = 1;
        quint64 count = 0; // samples
        NExtent data;
        quint32 setup = 0; // the checksum of the packet that Vorbis needs
    };

    void ReadItem(NByteParser& parser, NSoundItem& item) const;
    [[nodiscard]] QByteArray MakeVorbis(const NSoundItem& item) const;
    [[nodiscard]] QByteArray MakeSteps(const NSoundItem& item) const;

    NFileReaderPtr file;
    NCodec codec = NCodec::PCM16;
    quint64 end = 0;
    std::vector<NSoundItem> items;
};

}
