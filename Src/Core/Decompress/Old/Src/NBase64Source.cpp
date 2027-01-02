#include "NBase64Source.h"

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

bool IsSpace(const char letter)
{
    return letter == ' ' || letter == '\t' || letter == '\r' || letter == '\n';
}

}

NBase64Source::NBase64Source(NSourcePtr source)
    : source(std::move(source))
    , buffer(BUFFER_SIZE)
{
}

size_t NBase64Source::Read(quint8* out, const size_t size)
{
    constexpr qsizetype GROUP_SIZE = 4; // letters for three bytes
    while(this->readPos == this->data.size() && !this->isAtEnd)
    {
        const size_t count = this->source->Read(this->buffer.data(), this->buffer.size());
        this->isAtEnd = count == 0;
        for(const quint8 byte : std::span(this->buffer).first(count))
        {
            const char letter = static_cast<char>(byte);
            if(!IsSpace(letter))
            {
                this->letters += letter == '-' ? '+' : letter == '_' ? '/'
                                                                     : letter; // the form for links
            }
        }
        const qsizetype ready = this->isAtEnd ? this->letters.size() : this->letters.size() / GROUP_SIZE * GROUP_SIZE;
        const QByteArray::FromBase64Result result = QByteArray::fromBase64Encoding(this->letters.first(ready), QByteArray::AbortOnBase64DecodingErrors);
        if(!result)
        {
            ThrowDamaged();
        }
        this->data = result.decoded;
        this->readPos = 0;
        this->letters.remove(0, ready);
    }
    const size_t count = std::min(size, static_cast<size_t>(this->data.size() - this->readPos));
    std::memcpy(out, this->data.constData() + this->readPos, count);
    this->readPos += static_cast<qsizetype>(count);
    return count;
}

bool NBase64Source::IsText(const QByteArrayView text)
{
    const bool isText = std::ranges::all_of(text, [](const char letter)
                                            {
                                                return IsSpace(letter) || (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9') || letter == '+' || letter == '/' || letter == '-' || letter == '_' || letter == '=';
                                            });
    return isText;
}

}
