#include "NXmemDecoder.h"

#include "NLzxSource.h"

namespace NoAdZip
{

namespace
{

// Leaves out the sizes between the frames.
class NXmemFrames final : public NByteSource
{
public:
    explicit NXmemFrames(NSourcePtr packed)
        : packed(std::move(packed))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        if(this->left == 0)
        {
            this->left = ReadSize();
        }
        const size_t count = this->packed->Read(out, std::min(size, this->left));
        this->left -= count;
        return count;
    }

private:
    // 0 at the end
    [[nodiscard]] size_t ReadSize()
    {
        constexpr quint8 HAS_UNPACKED_SIZE = 0xFF; // for a frame that is not full
        std::array<quint8, 2> size{};
        if(this->packed->ReadFully(size.data(), size.size()) < size.size())
        {
            return 0;
        }
        if(size[0] == HAS_UNPACKED_SIZE)
        {
            std::array<quint8, 3> rest{}; // the end of the unpacked size, and the packed one
            if(this->packed->ReadFully(rest.data(), rest.size()) < rest.size())
            {
                return 0;
            }
            size = { rest[1], rest[2] };
        }
        const size_t result = static_cast<size_t>(size[0]) << 8 | size[1];
        return result;
    }

    NSourcePtr packed;
    size_t left = 0;
};

}

NXmemDecoder::NXmemDecoder(NSourcePtr packed, quint64 size)
{
    constexpr NLzxStyle STYLE{ 17 };
    this->frames = std::make_unique<NLzxSource>(MakeInput(std::make_unique<NXmemFrames>(std::move(packed))), STYLE, size);
}

size_t NXmemDecoder::Read(quint8* out, size_t size)
{
    const size_t count = this->frames->Read(out, size);
    return count;
}

}
