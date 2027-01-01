#pragma once

#include "NOpusCoder.h"
#include "NVoiceLines.h"

namespace NoAdZip
{

// One channel of a voice in Opus. Each sample comes from the last ones, from the wave before, and from some pulses.
class NVoiceChannel final
{
public:
    // What a frame can use of the one before it
    enum class NLink : quint8
    {
        NONE,
        SOUND, // the samples, but no numbers
        ALL
    };

    // rate: 8000, 12000, or 16000. It can change between frames. partCount: 2 or 4 parts with 5 milliseconds each
    void SetSize(quint32 rate, size_t partCount);
    // hasVoice: the packet says that somebody is speaking. Returns the samples.
    [[nodiscard]] std::span<const qint16> Decode(NOpusCoder& coder, bool hasVoice, NLink link);
    // Reads a frame, but does not need it.
    void Skip(NOpusCoder& coder, NLink link);
    // Lets the sound end for a frame that is missing.
    [[nodiscard]] std::span<const qint16> Fade();
    // Forgets the last sound, if frames were left out.
    void Restart();
    [[nodiscard]] size_t GetFrameSize() const;

private:
    static constexpr size_t MAX_PARTS = 4;
    static constexpr size_t BLOCK_SIZE = 16;
    static constexpr size_t MAX_FRAME_SIZE = 320;
    static constexpr size_t ECHO_SIZE = 5;

    enum class NKind : quint8
    {
        SILENCE,
        NOISE,
        VOICE
    };
    // The numbers of a frame
    struct NFrame
    {
        NKind kind = NKind::SILENCE;
        size_t offset = 0;
        std::array<int, MAX_PARTS> gains{};
        size_t book = 0;
        std::array<int, NVoiceLines::MAX_ORDER> lines{};
        size_t blend = 0;
        int lag = 0;
        size_t curve = 0;
        size_t echoKind = 0;
        std::array<size_t, MAX_PARTS> echoes{};
        size_t echoScale = 0;
        quint32 seed = 0;
        std::array<int, MAX_FRAME_SIZE + BLOCK_SIZE> pulses{};
    };

    [[nodiscard]] NFrame Read(NOpusCoder& coder, bool hasVoice, NLink link);
    void ReadVoice(NOpusCoder& coder, NLink link, NFrame& frame);
    void ReadPulses(NOpusCoder& coder, NFrame& frame) const;
    [[nodiscard]] std::array<qint32, MAX_PARTS> GetGains(const NFrame& frame, NLink link);
    [[nodiscard]] size_t GetLag(const NFrame& frame, size_t part) const;
    void Make(const NFrame& frame, const std::array<qint32, MAX_PARTS>& gains, const std::array<NVoiceLines::NFilter, 2>& filters);
    void MakeEcho(const NFrame& frame, size_t part, size_t lag, const NVoiceLines::NFilter& filter, qint32 gain, qint32 change);
    void Move();

    quint32 rate = 0;
    size_t partCount = 0;
    size_t partSize = 0;
    size_t order = 0;
    size_t historySize = 0;
    size_t usedSize = 0; // of the last frame
    const NVoiceTables::NLines* tables = nullptr;

    std::vector<qint16> sound;                         // the samples of the last 20 milliseconds, and then the ones of the frame
    std::vector<qint32> source;                        // the same before the filter
    std::array<qint32, NVoiceLines::MAX_ORDER> last{}; // samples with more bits, the last one at the end
    NVoiceLines::NLines lines{};
    NVoiceLines::NFilter filter{};
    qint32 gain = 1 << 16;
    int gainIndex = 0;
    int lag = 0;
    bool wasVoice = false;
    bool isFirst = true;
};

}
