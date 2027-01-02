#include "NLzfseDecoder.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NLzfseBlock.h"

namespace NoAdZip
{

NLzfseDecoder::NLzfseDecoder(NInputPtr input)
    : input(std::move(input))
{
}

bool NLzfseDecoder::IsMatch(const QByteArray& head)
{
    const bool isMatch = head.startsWith("bvx2") || head.startsWith("bvx1") || head.startsWith("bvxn") || head.startsWith("bvx-") || head == "bvx$";
    return isMatch;
}

size_t NLzfseDecoder::Read(quint8* out, size_t size)
{
    while(this->readPos == this->data.size() && size > 0)
    {
        if(!ReadBlock())
        {
            return 0;
        }
    }
    const size_t count = std::min(size, this->data.size() - this->readPos);
    std::copy_n(this->data.data() + this->readPos, count, out);
    this->readPos += count;
    return count;
}

void NLzfseDecoder::Load(size_t size)
{
    constexpr size_t STEP = 1024 * 1024; // The size can be wrong, so the buffer grows with the data.
    while(size > 0)
    {
        const size_t count = std::min(size, STEP);
        const size_t start = this->packed.size();
        this->packed.resize(start + count);
        this->input->ReadExact(this->packed.data() + start, count);
        size -= count;
    }
}

bool NLzfseDecoder::ReadBlock()
{
    constexpr size_t HISTORY = 256 * 1024;
    constexpr size_t STEP = 1024 * 1024;
    constexpr size_t MAX_SIZE = 32 * 1024 * 1024; // The matches of one block cannot give more.
    constexpr size_t MAX_RATIO = 256;             // of LZVN
    constexpr size_t MAX_HEADER = 1024;
    constexpr size_t OLD_HEADER = 772;
    constexpr size_t NEW_HEADER = 32;
    constexpr size_t BASE_SIZE = 8;
    constexpr quint32 MASK = 0xFFFFF;
    if(this->data.size() > HISTORY)
    {
        this->data.erase(this->data.begin(), this->data.end() - static_cast<ptrdiff_t>(HISTORY));
    }
    this->readPos = this->data.size();
    if(this->storedLeft == 0)
    {
        this->packed.clear();
        Load(sizeof(quint32));
        const QByteArray magic(reinterpret_cast<const char*>(this->packed.data()), sizeof(quint32));
        if(magic == "bvx$")
        {
            return false;
        }
        Load(sizeof(quint32));
        const auto get = [this](const size_t pos)
        {
            return qFromLittleEndian<quint32>(this->packed.data() + pos);
        };
        const size_t size = get(sizeof(quint32));
        size_t maxSize = MAX_SIZE;
        if(magic == "bvx-")
        {
            this->storedLeft = size;
            return true;
        }
        if(magic == "bvxn")
        {
            Load(sizeof(quint32));
            const size_t packedSize = get(BASE_SIZE);
            maxSize = packedSize * MAX_RATIO;
            Load(packedSize);
        }
        else if(magic == "bvx2")
        {
            Load(NEW_HEADER - BASE_SIZE);
            const quint64 first = qFromLittleEndian<quint64>(this->packed.data() + BASE_SIZE);
            const quint64 second = qFromLittleEndian<quint64>(this->packed.data() + BASE_SIZE + sizeof(quint64));
            const size_t headerSize = get(NEW_HEADER - sizeof(quint64));
            if(headerSize < NEW_HEADER || headerSize > MAX_HEADER)
            {
                ThrowDamaged();
            }
            Load(headerSize - NEW_HEADER + (first >> 20 & MASK) + (second >> 40 & MASK));
        }
        else if(magic == "bvx1")
        {
            Load(OLD_HEADER - BASE_SIZE);
            Load(std::min(get(20), MASK) + std::min(get(24), MASK));
        }
        else
        {
            ThrowDamaged();
        }
        if(size > maxSize)
        {
            ThrowDamaged();
        }
        size_t pos = this->data.size();
        this->data.resize(pos + size);
        static_cast<void>(NLzfseBlock::UnpackBlock(this->packed, this->data, pos));
    }
    else
    {
        const size_t count = std::min(this->storedLeft, STEP);
        const size_t start = this->data.size();
        this->data.resize(start + count);
        this->input->ReadExact(this->data.data() + start, count);
        this->storedLeft -= count;
    }
    return true;
}

}
