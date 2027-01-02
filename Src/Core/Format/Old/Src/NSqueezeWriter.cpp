#include "NSqueezeWriter.h"

#include "NByteBuilder.h"
#include "NHuffmanLengths.h"
#include "NLsbBitWriter.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 REPEAT_MARK = 0x90;
constexpr quint32 END_SYMBOL = 256;
constexpr size_t SYMBOLS = END_SYMBOL + 1;
constexpr unsigned MAX_CODE_BITS = 16;

// A repeated byte becomes the byte, a mark, and how often it comes.
std::vector<quint8> PackRuns(std::span<const quint8> data)
{
    constexpr size_t MIN_RUN = 4;
    constexpr size_t MAX_RUN = 255;
    std::vector<quint8> packed;
    size_t pos = 0;
    while(pos < data.size())
    {
        const quint8 value = data[pos];
        size_t run = 1;
        while(run < MAX_RUN && pos + run < data.size() && data[pos + run] == value)
        {
            run++;
        }
        if(value == REPEAT_MARK || run < MIN_RUN)
        {
            run = 1;
            packed.push_back(value);
            if(value == REPEAT_MARK)
            {
                packed.push_back(0);
            }
        }
        else
        {
            packed.insert(packed.end(), { value, REPEAT_MARK, static_cast<quint8>(run) });
        }
        pos += run;
    }
    return packed;
}

// The code as a tree. Children are other nodes, or -1 - symbol.
class NTree final
{
public:
    NTree(std::span<const quint8> lengths, std::span<const quint32> codes)
    {
        this->nodes.push_back({ 0, 0 });
        for(size_t symbol = 0; symbol < lengths.size(); symbol++)
        {
            size_t node = 0;
            for(unsigned bit = 0; bit < lengths[symbol]; bit++)
            {
                const size_t side = (codes[symbol] >> bit) & 1;
                if(bit + 1U == lengths[symbol])
                {
                    this->nodes[node][side] = -1 - static_cast<int>(symbol);
                }
                else
                {
                    if(this->nodes[node][side] == 0)
                    {
                        this->nodes[node][side] = static_cast<int>(this->nodes.size());
                        this->nodes.push_back({ 0, 0 });
                    }
                    node = static_cast<size_t>(this->nodes[node][side]);
                }
            }
        }
    }

    void Write(NByteBuilder& out) const
    {
        out.AddLe(static_cast<quint16>(this->nodes.size()));
        for(const std::array<int, 2>& node : this->nodes)
        {
            out.AddLe(static_cast<quint16>(node[0]));
            out.AddLe(static_cast<quint16>(node[1]));
        }
    }

private:
    std::vector<std::array<int, 2>> nodes;
};

}

QStringList NSqueezeWriter::GetSuffixes() const
{
    return { QStringLiteral("sq"), QStringLiteral("sq2"), QStringLiteral("qqq") };
}

bool NSqueezeWriter::CanPackMany() const
{
    return false;
}

void NSqueezeWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NPackItem& item = job.items.first();
    const QByteArray data = input.Read(item);
    const std::span<const quint8> original(reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()));
    const quint16 sum = std::accumulate(original.begin(), original.end(), quint16{ 0 }, [](quint16 total, quint8 value)
                                        {
                                            return static_cast<quint16>(total + value);
                                        });
    constexpr quint16 MAGIC = 0xFF76;
    constexpr quint16 MAGIC_2 = 0xFFFA;
    const QByteArray name = NPackField::GetDosName(item.path.section(QLatin1Char('/'), -1)) + '\0';
    NByteBuilder header;
    if(job.suffix == QLatin1StringView("sq2"))
    {
        header.AddLe(MAGIC_2);
        header.AddBytes(name);
        header.AddBytes(item.modified.toLocalTime().toString(QStringLiteral("MM/dd/yy hh:mm")).toLatin1() + '\0');
        header.AddLe(quint16{ 0 });
        header.AddLe(sum);
        header.AddLe(quint32{ 0 });
    }
    else
    {
        header.AddLe(MAGIC);
        header.AddLe(sum);
        header.AddBytes(name);
    }
    if(original.empty())
    {
        header.AddLe(quint16{ 0 });
        out.Write(header.GetBytes());
        return;
    }

    const std::vector<quint8> packed = PackRuns(original);
    std::array<quint32, SYMBOLS> counts{};
    for(const quint8 value : packed)
    {
        counts[value]++;
    }
    counts[END_SYMBOL] = 1;
    std::array<quint8, SYMBOLS> lengths{};
    std::array<quint32, SYMBOLS> codes{};
    NHuffmanLengths::Make(counts, MAX_CODE_BITS, lengths);
    NHuffmanLengths::MakeReversedCodes(lengths, codes);
    NTree(lengths, codes).Write(header);
    out.Write(header.GetBytes());

    NLsbBitWriter writer;
    for(const quint8 value : packed)
    {
        writer.Write(codes[value], lengths[value]);
    }
    writer.Write(codes[END_SYMBOL], lengths[END_SYMBOL]);
    writer.Align();
    out.Write(writer.GetBytes());
}

}
