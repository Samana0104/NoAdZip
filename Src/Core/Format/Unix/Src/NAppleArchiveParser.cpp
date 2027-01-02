#include "NAppleArchiveParser.h"

#include "NByteParser.h"
#include "NTimeDecoder.h"
#include "NUnixMode.h"

// The fields are known from libNeoAppleArchive (MIT license, see Licenses/THIRD_PARTY_NOTICES.txt).

namespace NoAdZip
{

namespace
{

constexpr qsizetype MAGIC_SIZE = 4;

}

NAppleArchiveParser::NAppleArchiveParser(const NContainer& container)
    : container(container)
{
}

bool NAppleArchiveParser::IsMatch(const QByteArray& head)
{
    const bool isMatch = head.startsWith("AA01") || head.startsWith("YAA1");
    return isMatch;
}

NArchiveReaderPtr NAppleArchiveParser::Parse()
{
    this->reader = std::make_unique<NPackedReader>();
    this->input = std::make_unique<NInputBuffer>(this->container.Open());
    try
    {
        ReadEntries();
        this->container.Finish(*this->reader);
    }
    catch(const NArchiveError& error)
    {
        const bool isUsable = !this->reader->GetEntries().isEmpty() && error.GetKind() != NArchiveErrorKind::CANCELED;
        if(!isUsable)
        {
            throw;
        }
        this->reader->SetListError(error);
    }
    for(const auto& [entry, cluster] : this->emptyEntries)
    {
        if(this->clusters.contains(cluster))
        {
            this->reader->MakeHardLink(entry, this->clusters.value(cluster));
        }
    }
    this->reader->RemoveReplaced();
    return std::move(this->reader);
}

bool NAppleArchiveParser::ReadHeader(NHeader& header)
{
    constexpr size_t KEY_SIZE = 3;
    constexpr qsizetype SHA1_SIZE = 20;
    constexpr qsizetype SHA256_SIZE = 32;
    constexpr qsizetype SHA384_SIZE = 48;
    constexpr qsizetype SHA512_SIZE = 64;
    if(this->input->IsAtEnd())
    {
        return false;
    }
    const QByteArray magic = this->input->ReadBytes(MAGIC_SIZE);
    const quint16 size = this->input->ReadLe16();
    if(!IsMatch(magic) || size < MAGIC_SIZE + sizeof(size))
    {
        ThrowDamaged();
    }
    NByteParser fields(this->input->ReadBytes(size - MAGIC_SIZE - sizeof(size)));
    header = {};
    while(fields.GetLeft() > 0)
    {
        const QByteArray key = fields.ReadBytes(KEY_SIZE);
        const char type = static_cast<char>(fields.ReadU8());
        quint64 number = 0;
        QByteArray bytes;
        QDateTime time;
        quint64 blob = 0;
        switch(type)
        {
        case '*':
            break;
        case '1':
            number = fields.ReadU8();
            break;
        case '2':
            number = fields.ReadLe16();
            break;
        case '4':
            number = fields.ReadLe32();
            break;
        case '8':
            number = fields.ReadLe64();
            break;
        case 'A':
            blob = fields.ReadLe16();
            break;
        case 'B':
            blob = fields.ReadLe32();
            break;
        case 'C':
            blob = fields.ReadLe64();
            break;
        case 'F':
            bytes = fields.ReadBytes(sizeof(quint32));
            break;
        case 'G':
            bytes = fields.ReadBytes(SHA1_SIZE);
            break;
        case 'H':
            bytes = fields.ReadBytes(SHA256_SIZE);
            break;
        case 'I':
            bytes = fields.ReadBytes(SHA384_SIZE);
            break;
        case 'J':
            bytes = fields.ReadBytes(SHA512_SIZE);
            break;
        case 'P':
            bytes = fields.ReadBytes(fields.ReadLe16());
            break;
        case 'S':
        case 'T':
            time = NTimeDecoder::FromUnix(static_cast<qint64>(fields.ReadLe64()));
            fields.Skip(type == 'T' ? sizeof(quint32) : 0);
            break;
        default:
            ThrowUnsupported(QStringLiteral("Apple Archive: ") + QString::fromLatin1(key) + QLatin1Char(type));
        }
        if(key == "TYP")
        {
            header.kind = static_cast<char>(number);
        }
        else if(key == "PAT")
        {
            header.entry.path = QString::fromUtf8(bytes);
        }
        else if(key == "LNK")
        {
            header.entry.linkTarget = QString::fromUtf8(bytes);
        }
        else if(key == "MOD")
        {
            header.entry.isExecutable = NUnixMode(static_cast<quint32>(number)).IsExecutable();
        }
        else if(key == "MTM")
        {
            header.entry.modified = time;
        }
        else if(key == "HLC" || (key == "SLC" && header.cluster == 0))
        {
            header.cluster = (number << 1 | (key == "SLC" ? 1 : 0)) + 1;
        }
        else if(key == "DAT")
        {
            header.hasData = true;
            header.file.offset = header.blobSize;
            header.file.size = blob;
        }
        else if((key == "SH1" && bytes.size() == SHA1_SIZE) || (key == "SH2" && bytes.size() == SHA256_SIZE))
        {
            header.file.hash = bytes;
        }
        if(blob > std::numeric_limits<quint64>::max() / 2 - header.blobSize)
        {
            ThrowDamaged();
        }
        header.blobSize += blob;
    }
    return true;
}

void NAppleArchiveParser::ReadEntries()
{
    constexpr char FOLDER = 'D';
    constexpr char FILE = 'F';
    constexpr char LINK = 'L';
    NHeader header;
    while(ReadHeader(header))
    {
        const quint64 start = this->input->GetOffset();
        NArchiveEntry& entry = header.entry;
        if(header.kind == FOLDER && !entry.path.isEmpty())
        {
            entry.isDirectory = true;
            entry.linkTarget.clear();
            this->reader->AddEntry(std::move(entry));
        }
        else if(header.kind == LINK)
        {
            entry.isExecutable = false;
            this->reader->AddEntry(std::move(entry));
        }
        else if(header.kind == FILE)
        {
            entry.linkTarget.clear();
            const qsizetype index = this->reader->GetEntries().size();
            if(header.hasData)
            {
                header.file.offset += start;
                entry.size = static_cast<qint64>(*header.file.size);
                this->container.AddFile(*this->reader, std::move(entry), std::move(header.file));
                if(header.cluster != 0 && !this->clusters.contains(header.cluster))
                {
                    this->clusters.insert(header.cluster, index);
                }
            }
            else
            {
                this->reader->AddEntry(std::move(entry));
                if(header.cluster != 0)
                {
                    this->emptyEntries.emplace_back(index, header.cluster);
                }
            }
        }
        this->input->Skip(header.blobSize);
    }
}

}
