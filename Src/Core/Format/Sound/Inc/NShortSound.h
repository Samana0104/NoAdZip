#pragma once

#include "NPackInput.h"
#include "NSoundFiles.h"

namespace NoAdZip
{

// A sound as plain samples with 16 bits, which every game can play. The file can be in any format that this app can unpack.
class NShortSound final
{
public:
    explicit NShortSound(const NPackItem& item);

    [[nodiscard]] unsigned GetChannels() const;
    [[nodiscard]] quint32 GetRate() const;
    [[nodiscard]] quint64 GetCount() const; // of samples in each channel
    [[nodiscard]] quint64 GetSize() const;  // of all samples in bytes
    // For each channel the bit of its speaker, as in WAV files
    [[nodiscard]] quint32 GetSpeakers() const;
    // The next samples of all channels, fewer at the end
    using NUse = std::function<void(std::span<const qint16> samples)>;
    // Reports to the monitor.
    void Read(const NPackMonitor& monitor, const NUse& use) const;
    void Write(const NPackMonitor& monitor, NByteSink& sink) const;

private:
    NSound sound;
    quint64 count = 0;
    quint64 fileSize = 0;
};

}
