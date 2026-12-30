#pragma once

namespace NoAdZip
{

class NArchiveHub;

// The list of all formats and writers. A new one is added here.
class NFormatRegistry final
{
public:
    NFormatRegistry() = delete;

    static void Register(NArchiveHub& hub);
};

}
