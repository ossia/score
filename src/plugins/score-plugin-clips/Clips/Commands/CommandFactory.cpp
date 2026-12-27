#include "CommandFactory.hpp"

namespace Clips
{
const CommandGroupKey& CommandFactoryName()
{
  static const CommandGroupKey key{"Clips"};
  return key;
}
}

template <>
const CommandGroupKey& CommandFactoryName<Clips::ClipModel>()
{
  return Clips::CommandFactoryName();
}
