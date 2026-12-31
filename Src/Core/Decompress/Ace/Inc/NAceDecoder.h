#pragma once

#include "NAceCodes.h"
#include "NAceMode.h"
#include "NAcePicture.h"
#include "NAceSound.h"
#include "NByteSource.h"
#include "NInputBuffer.h"

namespace NoAdZip
{

enum class NAceMethod : quint8
{
    STORE = 0,
    LZ77 = 1,   // version 1
    BLOCKED = 2 // version 2
};

struct NAceFile
{
    std::function<NSourcePtr()> open;
    NAceMethod method = NAceMethod::STORE;
    quint64 size = 0; // after unpacking
    unsigned windowBits = 0;
};

// Unpacks files of ACE archives one after another. In solid archives, a file can refer back to the files before it.
class NAceDecoder final : public NByteSource
{
public:
    explicit NAceDecoder(std::vector<NAceFile> files);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    static constexpr size_t CHUNK_SIZE = 64 * 1024;

    [[nodiscard]] bool OpenNextFile();
    void Produce();
    void ProduceStored();
    void ProduceProgram();
    void ProduceDelta();
    void ProduceSound();
    void ProducePicture();
    void SetMode(const NAceMode& mode);

    // Writes at least goal bytes to the window, unless a new mode follows. Throws DAMAGED if it would be more than limit.
    [[nodiscard]] std::span<const quint8> DecodeLz77(size_t goal, size_t limit);
    void ReadCodes();
    // Moves the window back if there is no room for size more bytes.
    void MakeRoom(size_t size);
    void AddToWindow(std::span<const quint8> data);

    std::vector<NAceFile> files;
    size_t fileIndex = 0;
    NAceMethod method = NAceMethod::STORE;
    quint64 fileSize = 0;
    quint64 filePos = 0;
    NSourcePtr stored;
    NInputPtr input;
    std::optional<NMsbBitReader> bits;

    NAceMode mode;
    std::optional<NAceMode> nextMode;
    std::optional<NAceSound> sound;
    std::unique_ptr<NAcePicture> picture;
    std::unique_ptr<NAceCodes> mainCodes;
    std::unique_ptr<NAceCodes> lengthCodes;
    quint32 blockLeft = 0; // symbols
    std::array<size_t, 4> distances{};
    quint8 lastDelta = 0;
    size_t soundLeft = 0;
    std::vector<quint8> programRest; // the start of a jump whose end has not been unpacked yet

    size_t historySize = 0;
    size_t capacity = 0;
    std::unique_ptr<quint8[]> window;
    size_t windowPos = 0;

    std::vector<quint8> buffer;     // output of the modes that change the data
    std::span<const quint8> output; // what Read has not taken yet
};

}
