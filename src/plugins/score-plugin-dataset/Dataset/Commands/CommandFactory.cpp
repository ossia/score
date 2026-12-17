#include "CommandFactory.hpp"

namespace Dataset
{
const CommandGroupKey& CommandFactoryName()
{
  static const CommandGroupKey key{"Dataset"};
  return key;
}
}
