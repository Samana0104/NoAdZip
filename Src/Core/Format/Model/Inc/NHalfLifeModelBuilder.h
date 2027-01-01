#pragma once

#include "NModelInput.h"

namespace NoAdZip
{

// A model of Half-Life with one bone, one movement that stands still, and all pictures inside
class NHalfLifeModelBuilder final
{
public:
    NHalfLifeModelBuilder() = delete;

    [[nodiscard]] static std::vector<quint8> Make(const NModelInput& model);
};

}
