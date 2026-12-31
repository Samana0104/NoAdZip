#include "NFuzzInput.h"

#include "NArchiveError.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

constexpr size_t READ_SIZE = 64 * 1024;
constexpr quint64 MAX_UNPACKED_SIZE = 2 * 1024 * 1024; // enough to fill and move the window of a decoder

}

NFuzzInput::NFuzzInput(const quint8* data, size_t size)
    : data(data, size)
{
}

quint8 NFuzzInput::TakeByte()
{
    quint8 value = 0;
    if(!this->data.empty())
    {
        value = this->data.front();
        this->data = this->data.subspan(1);
    }
    return value;
}

size_t NFuzzInput::GetLeft() const
{
    return this->data.size();
}

NInputPtr NFuzzInput::MakeInput() const
{
    const QByteArray bytes(reinterpret_cast<const char*>(this->data.data()), static_cast<qsizetype>(this->data.size()));
    NInputPtr input = NoAdZip::MakeInput(std::make_unique<NMemorySource>(bytes));
    return input;
}

void NFuzzInput::Drain(const std::function<NSourcePtr()>& make)
{
    try
    {
        const NSourcePtr source = make();
        Drain(*source);
    }
    catch(const NArchiveError&)
    {
        // The usual end for made-up data
    }
}

void NFuzzInput::Drain(NByteSource& source)
{
    std::vector<quint8> buffer(READ_SIZE);
    quint64 size = 0;
    while(size < MAX_UNPACKED_SIZE)
    {
        const size_t count = source.Read(buffer.data(), buffer.size());
        if(count == 0)
        {
            break;
        }
        size += count;
    }
}

}
