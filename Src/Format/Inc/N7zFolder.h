#pragma once

#include <QByteArray>

#include "NByteSource.h"
#include "NFileReader.h"
#include "NKeyMaker.h"

namespace NoAdZip
{

// One decoder of a folder
struct N7zCoder
{
    quint64 method = 0;
    QByteArray props;
    quint32 inputCount = 1;
    quint32 firstInput = 0; // number of its first input among all inputs of the folder
    quint64 size = 0;       // of the unpacked data
};

struct N7zPackedStream
{
    quint64 offset = 0;
    quint64 size = 0;
};

// A unit of packed data in a 7z archive, which can hold many files. The coders form a tree:
// each input is either the output of another coder or a packed stream in the file.
class N7zFolder final
{
public:
    // Builds the decoders. Throws UNSUPPORTED or ENCRYPTED for coders that cannot be used.
    [[nodiscard]] NSourcePtr Open(const NFileReaderPtr& file, const NKeyMakerPtr& keys) const;
    [[nodiscard]] quint64 GetSize() const;
    [[nodiscard]] quint64 GetMemory() const;
    [[nodiscard]] bool IsEncrypted() const;
    // Throws DAMAGED if the coders are not connected to a tree.
    void Check() const;

    std::vector<N7zCoder> coders;
    // For each input: the coder that makes its data, or a packed stream if there is none
    std::vector<std::optional<size_t>> inputCoders;
    std::vector<size_t> inputStreams;
    std::vector<N7zPackedStream> packedStreams;
    size_t mainCoder = 0;
    std::optional<quint32> crc;

private:
    [[nodiscard]] NSourcePtr OpenCoder(const NFileReaderPtr& file, const NKeyMakerPtr& keys, size_t index) const;
    [[nodiscard]] NSourcePtr OpenInput(const NFileReaderPtr& file, const NKeyMakerPtr& keys, size_t input) const;
    void CountCoders(size_t index, size_t& count) const;
};

}
