#include "NAesCryptWriter.h"

#include <QMessageAuthenticationCode>
#include <QRandomGenerator>

#include "NAesCryptFormat.h"
#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NChainSink.h"

namespace NoAdZip
{

namespace
{

// Adds everything to a signature on its way to the file.
class NSigningSink final : public NByteSink
{
public:
    NSigningSink(NByteSink& sink, const QByteArray& key)
        : sink(sink)
        , mac(QCryptographicHash::Sha256, key)
    {
    }

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override
    {
        this->mac.addData(QByteArrayView(data, static_cast<qsizetype>(size)));
        this->sink.Write(data, size);
    }

    [[nodiscard]] QByteArray GetSignature() const
    {
        const QByteArray signature = this->mac.result();
        return signature;
    }

private:
    NByteSink& sink;
    QMessageAuthenticationCode mac;
};

QByteArray MakeRandom(quint64 size)
{
    QByteArray bytes(static_cast<qsizetype>(size), '\0');
    std::ranges::generate(bytes, []
                          {
                              return static_cast<char>(QRandomGenerator::system()->generate());
                          });
    return bytes;
}

}

QStringList NAesCryptWriter::GetSuffixes() const
{
    return { QStringLiteral("aes") };
}

bool NAesCryptWriter::CanPackMany() const
{
    return false;
}

bool NAesCryptWriter::CanEncrypt() const
{
    return true;
}

void NAesCryptWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint8 VERSION = 2;
    const QList<NPackItem> files = job.GetFiles();
    if(job.password.isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::ENCRYPTED);
    }
    if(files.size() != 1)
    {
        throw NArchiveError(NArchiveErrorKind::NEEDS_CONTAINER);
    }
    const QByteArray start = MakeRandom(NAesCryptFormat::BLOCK_SIZE);
    const QByteArray dataStart = MakeRandom(NAesCryptFormat::BLOCK_SIZE);
    const QByteArray dataKey = MakeRandom(NAesCryptFormat::KEY_SIZE);
    const QByteArray key = NAesCryptFormat::MakeKey(job.password, start);
    NByteBuilder head;
    head.AddBytes(QByteArray(NAesCryptFormat::MAGIC.data()));
    head.AddU8(VERSION);
    head.AddU8(0);
    head.AddBe(quint16{ 0 }); // no notes
    head.AddBytes(start);
    out.Write(head.GetBytes());
    NSigningSink keySink(out, key);
    NChainSink keyChain(keySink, key, start);
    keyChain.Write(dataStart + dataKey);
    keyChain.Finish();
    out.Write(keySink.GetSignature());

    NSigningSink sink(out, dataKey);
    NChainSink chain(sink, dataKey, dataStart);
    input.Copy(files.first(), chain);
    chain.Finish();
    const char used = static_cast<char>(files.first().size % NAesCryptFormat::BLOCK_SIZE);
    out.Write(QByteArray(1, used) + sink.GetSignature());
}

}
