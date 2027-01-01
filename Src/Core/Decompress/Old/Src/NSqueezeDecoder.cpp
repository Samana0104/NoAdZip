#include "NSqueezeDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t MAX_NODES = 256;
constexpr int END_SYMBOL = 256;

}

NSqueezeDecoder::NSqueezeDecoder(NInputPtr input)
    : NWindowDecoder(0, 1)
    , input(std::move(input))
    , bits(*this->input)
{
}

void NSqueezeDecoder::Decode()
{
    if(this->nodes.empty())
    {
        const size_t count = this->input->ReadLe16();
        if(count > MAX_NODES)
        {
            ThrowDamaged();
        }
        if(count == 0)
        {
            this->isFinished = true;
            return;
        }
        this->nodes.resize(count);
        for(NNode& node : this->nodes)
        {
            node[0] = static_cast<qint16>(this->input->ReadLe16());
            node[1] = static_cast<qint16>(this->input->ReadLe16());
        }
    }
    this->bits.CheckEnd();
    while(this->writePos < this->writeLimit)
    {
        // Nodes are positive, and symbols are stored as -1 - symbol.
        int node = 0;
        size_t depth = 0;
        do
        {
            if(static_cast<size_t>(node) >= this->nodes.size() || depth > MAX_NODES)
            {
                ThrowDamaged();
            }
            node = this->nodes[static_cast<size_t>(node)][this->bits.Read(1)];
            depth++;
        } while(node >= 0);
        const int symbol = -1 - node;
        if(symbol >= END_SYMBOL)
        {
            this->isFinished = true;
            break;
        }
        this->window[this->writePos++] = static_cast<quint8>(symbol);
    }
}

}
