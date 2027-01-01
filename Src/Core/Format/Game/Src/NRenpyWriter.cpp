#include "NRenpyWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 KEY = 0x42424242; // The numbers in the list are mixed with this. Any number is fine.

// The list is a Python object in the format "pickle".
class NPickleBuilder final
{
public:
    NPickleBuilder()
    {
        constexpr quint8 VERSION = 2;
        this->bytes.AddU8(0x80);
        this->bytes.AddU8(VERSION);
        AddCode('}');
    }

    void AddFile(const QByteArray& path, quint64 offset, quint64 size)
    {
        AddText(path);
        AddCode(']');
        AddNumber(offset ^ KEY);
        AddNumber(size ^ KEY);
        this->bytes.AddU8(0x86); // a pair of the last two
        AddCode('a');            // into the list
        AddCode('s');            // the list into the dictionary, with the text as its key
    }

    [[nodiscard]] const std::vector<quint8>& Finish()
    {
        AddCode('.');
        return this->bytes.GetBytes();
    }

private:
    void AddCode(char code)
    {
        this->bytes.AddU8(static_cast<quint8>(code));
    }

    void AddText(const QByteArray& text)
    {
        AddCode('X');
        this->bytes.AddLe(static_cast<quint32>(text.size()));
        this->bytes.AddBytes(text);
    }

    void AddNumber(quint64 number)
    {
        if(number <= static_cast<quint64>(std::numeric_limits<qint32>::max()))
        {
            AddCode('J');
            this->bytes.AddLe(static_cast<quint32>(number));
            return;
        }
        this->bytes.AddU8(0x8A);
        this->bytes.AddU8(sizeof(number));
        this->bytes.AddLe(number);
    }

    NByteBuilder bytes;
};

[[nodiscard]] QByteArray MakeHeader(quint64 listStart)
{
    const QString header = QStringLiteral("RPA-3.0 %1 %2\n").arg(listStart, 16, 16, QLatin1Char('0')).arg(KEY, 8, 16, QLatin1Char('0'));
    return header.toLatin1();
}

}

QStringList NRenpyWriter::GetSuffixes() const
{
    return { QStringLiteral("rpa") };
}

bool NRenpyWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NRenpyWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    out.Write(MakeHeader(0));
    NPickleBuilder list;
    for(const NPackItem& file : job.GetFiles())
    {
        list.AddFile(NPackField::GetPath(file, '/'), out.GetPos(), file.size);
        input.Copy(file, out);
    }
    const QByteArray header = MakeHeader(out.GetPos());
    out.Write(NZlibEncoder::Pack(list.Finish(), job.level));
    out.WriteAt(0, std::span(reinterpret_cast<const quint8*>(header.constData()), static_cast<size_t>(header.size())));
}

}
