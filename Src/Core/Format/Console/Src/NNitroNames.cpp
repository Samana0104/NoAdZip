#include "NNitroNames.h"

#include "NByteBuilder.h"
#include "NPackField.h"

namespace NoAdZip
{

NNitroNames::NNitroNames(const NPackNode& root, quint16 firstNumber)
{
    constexpr size_t FOLDER_SIZE = 8;
    constexpr quint16 FOLDER_START = 0xF000; // numbers of folders
    constexpr quint8 IS_FOLDER = 0x80;
    constexpr qsizetype MAX_NAME_SIZE = 127;
    struct NFolder
    {
        const NPackNode* node;
        quint16 parent;
    };
    std::vector<NFolder> folders{ { &root, 0 } }; // grows while it is used
    std::vector<quint32> starts;
    std::vector<quint16> numbers;
    NByteBuilder names;
    for(size_t index = 0; index < folders.size(); index++)
    {
        const NPackNode* const folder = folders[index].node;
        starts.push_back(static_cast<quint32>(names.GetBytes().size()));
        numbers.push_back(NPackField::Fit<quint16>(firstNumber + this->files.size()));
        for(const NPackNode* const node : folder->children)
        {
            const QByteArray name = node->name.toUtf8();
            if(name.size() > MAX_NAME_SIZE || node->item->IsLink())
            {
                ThrowUnsupported(node->item->path);
            }
            names.AddU8(static_cast<quint8>(name.size()) | (node->IsDirectory() ? IS_FOLDER : 0));
            names.AddBytes(name);
            if(node->IsDirectory())
            {
                names.AddLe(NPackField::Fit<quint16>(FOLDER_START + folders.size()));
                folders.push_back({ node, static_cast<quint16>(FOLDER_START + index) });
            }
            else
            {
                this->files.push_back(node->item);
            }
        }
        names.AddU8(0);
    }
    NByteBuilder bytes;
    for(size_t index = 0; index < folders.size(); index++)
    {
        bytes.AddLe(NPackField::Fit<quint32>(folders.size() * FOLDER_SIZE + starts[index]));
        bytes.AddLe(numbers[index]);
        bytes.AddLe(index == 0 ? static_cast<quint16>(folders.size()) : folders[index].parent);
    }
    bytes.AddBytes(names.GetBytes());
    this->table = bytes.GetBytes();
}

const std::vector<quint8>& NNitroNames::GetTable() const
{
    return this->table;
}

const std::vector<const NPackItem*>& NNitroNames::GetFiles() const
{
    return this->files;
}

}
