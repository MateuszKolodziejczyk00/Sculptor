#pragma once

#include "SculptorCoreTypes.h"


namespace spt::mat
{

namespace constants
{

constexpr Uint64 materialDataAlignmentBits = 5u;
constexpr Uint64 materialDataAlignment     = 1u << materialDataAlignmentBits;
constexpr Uint64 materialDataAlignmentMask = materialDataAlignment - 1u;

constexpr Uint16 invalidMaterialDataID = idxNone<Uint16>;

} // constants

} // namespace spt::mat
