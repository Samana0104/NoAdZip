#include "NArchiveHub.h"
#include "NFormatRegistry.h"
#include "NFuzzArchive.h"

using namespace NoAdZip;

namespace
{

// The whole list of formats. The first one that knows the file reads it, as in the app.
class NAnyFormat final : public NArchiveFormat
{
public:
    NAnyFormat()
    {
        NFormatRegistry::Register(this->hub);
    }

    [[nodiscard]] QStringList GetSuffixes() const override
    {
        const QStringList suffixes = this->hub.GetSuffixes();
        return suffixes;
    }

    [[nodiscard]] bool IsMatch(const NFileReader& file) const override
    {
        return this->hub.FindFormat(file) != nullptr;
    }

    [[nodiscard]] NArchiveReaderPtr Open(const NFileReaderPtr& file) const override
    {
        NArchiveReaderPtr reader = this->hub.FindFormat(*file)->Open(file);
        return reader;
    }

private:
    NArchiveHub hub;
};

}

// The first byte tells whether the rest is a file or the blocks of an image.
extern "C" int LLVMFuzzerTestOneInput(const quint8* data, size_t size)
{
    static const NAnyFormat FORMAT;
    if(size == 0)
    {
        return 0;
    }
    const std::span<const quint8> content(data + 1, size - 1);
    if(data[0] == 0)
    {
        NFuzzArchive::Run(FORMAT, content);
    }
    else
    {
        NFuzzArchive::RunBlocks(FORMAT, content);
    }
    return 0;
}
