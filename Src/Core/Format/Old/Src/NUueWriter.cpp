#include "NUueWriter.h"

namespace NoAdZip
{

namespace
{

constexpr size_t LINE_SIZE = 45; // bytes, which get 60 characters

// Six bits as a character. Many programs lose spaces, so 0 is another one.
char ToCharacter(quint32 bits)
{
    constexpr quint32 MASK = 0x3F;
    const quint32 value = bits & MASK;
    return value == 0 ? '`' : static_cast<char>(' ' + value);
}

}

QStringList NUueWriter::GetSuffixes() const
{
    return { QStringLiteral("uue"), QStringLiteral("uu") };
}

void NUueWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t BUFFER_SIZE = LINE_SIZE * 16 * 1024;
    std::vector<quint8> buffer(BUFFER_SIZE);
    for(const NPackItem& file : job.GetFiles())
    {
        out.Write((file.isExecutable ? QByteArrayLiteral("begin 755 ") : QByteArrayLiteral("begin 644 ")) + file.path.section(QLatin1Char('/'), -1).toUtf8() + '\n');
        const NSourcePtr source = input.Open(file);
        size_t size = 0;
        do
        {
            size = source->ReadFully(buffer.data(), buffer.size());
            QByteArray text;
            for(size_t start = 0; start < size; start += LINE_SIZE)
            {
                const size_t count = std::min(LINE_SIZE, size - start);
                text += ToCharacter(static_cast<quint32>(count));
                for(size_t pos = start; pos < start + count; pos += 3)
                {
                    const auto get = [&](size_t index) -> quint32
                    {
                        return index < start + count ? buffer[index] : 0;
                    };
                    const quint32 bits = get(pos) << 16 | get(pos + 1) << 8 | get(pos + 2);
                    text += ToCharacter(bits >> 18);
                    text += ToCharacter(bits >> 12);
                    text += ToCharacter(bits >> 6);
                    text += ToCharacter(bits);
                }
                text += '\n';
            }
            out.Write(text);
            input.GetMonitor().Advance(size);
        } while(size == buffer.size());
        out.Write(QByteArrayLiteral("`\nend\n"));
    }
}

}
