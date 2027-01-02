#include "NAppleArchiveWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCpioSource.h"
#include "NParallelEncoder.h"
#include "NPbzEncoder.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

// Joins the files and the fields in front of each one.
class NAppleArchiveSource final : public NByteSource
{
public:
    NAppleArchiveSource(const QList<NPackItem>& items, const NPackInput& input)
        : items(items)
        , input(input)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, const size_t size) override
    {
        size_t count = 0;
        while(count == 0 && size > 0 && (this->pendingPos < this->pending.size() || this->current || this->nextItem < this->items.size()))
        {
            if(this->pendingPos < this->pending.size())
            {
                count = std::min(size, static_cast<size_t>(this->pending.size() - this->pendingPos));
                std::memcpy(out, this->pending.constData() + this->pendingPos, count);
                this->pendingPos += static_cast<qsizetype>(count);
            }
            else if(this->current)
            {
                count = this->current->Read(out, size);
                if(count == 0)
                {
                    this->current.reset();
                }
            }
            else
            {
                const NPackItem& item = this->items.at(this->nextItem++);
                this->pending = MakeHeader(item);
                this->pendingPos = 0;
                if(NPackInput::GetSize(item) > 0 && !item.IsLink())
                {
                    this->current = this->input.Open(item);
                }
            }
        }
        return count;
    }

private:
    [[nodiscard]] static QByteArray MakeHeader(const NPackItem& item)
    {
        constexpr quint16 PERMISSIONS = 07777;
        constexpr quint16 BASE_SIZE = 6;
        NByteBuilder fields;
        const auto addText = [&fields](const QByteArrayView key, const QString& text)
        {
            const QByteArray bytes = text.toUtf8();
            if(bytes.size() > std::numeric_limits<qint16>::max())
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
            }
            fields.AddBytes(key.toByteArray());
            fields.AddLe(static_cast<quint16>(bytes.size()));
            fields.AddBytes(bytes);
        };
        fields.AddBytes(QByteArrayLiteral("TYP1"));
        fields.AddU8(item.IsLink() ? 'L' : item.isDirectory ? 'D'
                                                            : 'F');
        addText("PATP", item.path);
        if(item.IsLink())
        {
            addText("LNKP", QString::fromUtf8(item.linkTarget.toUtf8()));
        }
        fields.AddBytes(QByteArrayLiteral("MOD2"));
        fields.AddLe(static_cast<quint16>(NCpioSource::GetMode(item) & PERMISSIONS));
        if(item.modified.isValid())
        {
            fields.AddBytes(QByteArrayLiteral("MTMT"));
            fields.AddLe(static_cast<quint64>(NTimeEncoder::ToUnix(item.modified)));
            fields.AddLe(quint32{ 0 }); // nanoseconds
        }
        if(!item.IsLink() && !item.isDirectory)
        {
            fields.AddBytes(QByteArrayLiteral("DATC"));
            fields.AddLe(static_cast<quint64>(NPackInput::GetSize(item)));
        }
        NByteBuilder header;
        header.AddBytes(QByteArrayLiteral("AA01"));
        header.AddLe(static_cast<quint16>(fields.GetBytes().size() + BASE_SIZE));
        header.AddBytes(fields.GetBytes());
        const std::vector<quint8>& bytes = header.GetBytes();
        return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
    }

    const QList<NPackItem>& items;
    const NPackInput& input;
    qsizetype nextItem = 0;
    NSourcePtr current;
    QByteArray pending;
    qsizetype pendingPos = 0;
};

}

QStringList NAppleArchiveWriter::GetSuffixes() const
{
    return { QStringLiteral("yaa") };
}

void NAppleArchiveWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NPbzEncoder encoder(job.level == NPackLevel::BEST ? NPbzEncoder::NMethod::LZMA : NPbzEncoder::NMethod::LZFSE, job.level);
    encoder.SetMonitor(input.GetMonitor());
    NAppleArchiveSource source(job.items, input);
    NParallelEncoder::Run(source, encoder, out);
}

}
