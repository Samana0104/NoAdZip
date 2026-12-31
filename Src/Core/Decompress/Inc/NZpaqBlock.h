#pragma once

#include <QByteArray>
#include <QCryptographicHash>

#include "NInputBuffer.h"
#include "NZpaqModel.h"

namespace NoAdZip
{

// Reads one block of a ZPAQ archive. It describes how to unpack it, and holds one or more segments.
// A segment is a file or a part of one.
class NZpaqBlock final
{
public:
    struct NSegment
    {
        QByteArray name;
        QByteArray comment;
    };

    // Reads the start of the block. Throws DAMAGED if there is none.
    explicit NZpaqBlock(NInputPtr input);

    // The bytes that every block starts with. The first block in a file can leave out the first LOCATOR_SIZE bytes.
    [[nodiscard]] static QByteArray GetMark();
    static constexpr qsizetype LOCATOR_SIZE = 13;

    // Memory for unpacking
    [[nodiscard]] quint64 GetMemory() const;
    // Goes to the next segment, after Read or Skip has finished the one before. Returns nothing at the end of the block.
    [[nodiscard]] std::optional<NSegment> Next();
    // Unpacks the segment. Returns 0 at its end, after the checksum was checked.
    [[nodiscard]] size_t Read(quint8* out, size_t size);
    // Finds the end of the segment without unpacking it. After this, segments of this block can only be skipped.
    void Skip();

private:
    enum class NFilterState
    {
        UNKNOWN,
        NONE,
        PROGRAM
    };

    void Prepare();
    // Unpacks a part of the segment into ready.
    void Fill();
    void FillStored();
    // Reads one byte, or nothing at the end of the segment.
    [[nodiscard]] std::optional<quint8> ReadByte();
    [[nodiscard]] int ReadBit(int probability);
    void ReadFilter();
    void RunFilter(quint32 value);
    void FinishSegment(quint8 mark);

    NInputPtr input;
    std::array<int, 4> arrayBits{}; // of the program for the model, and of the filter
    std::vector<NZpaqModel::NComponent> components;
    std::vector<quint8> program;

    std::optional<NZpaqModel> model; // empty if the data is only stored
    NFilterState filterState = NFilterState::UNKNOWN;
    std::optional<NZpaqMachine> filter;
    quint64 steps = 0; // that the filter may still take
    bool isFilterRunning = false;
    bool isPrepared = false;
    quint32 low = 1;
    quint32 high = 0xFFFFFFFF;
    quint32 current = 0;    // or the size of the rest of the stored data
    bool isStarted = false; // the start of the packed data of this segment was read
    bool isDataEnd = false;
    bool isSegmentEnd = true;
    std::vector<quint8> ready;
    size_t readyPos = 0;
    QCryptographicHash hash{ QCryptographicHash::Sha1 };
};

}
