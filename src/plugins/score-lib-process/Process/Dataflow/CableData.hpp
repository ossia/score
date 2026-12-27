#pragma once
#include <score/model/path/Path.hpp>

#include <score_lib_process_export.h>

namespace Process
{
class Port;
enum class CableType
{
  ImmediateGlutton,
  ImmediateStrict,
  DelayedGlutton,
  DelayedStrict
};

//! Among the cables of the document and of its two ports; -1 for the end.
struct CablePlace
{
  int32_t document{-1}, source{-1}, sink{-1};
};

struct SCORE_LIB_PROCESS_EXPORT CableData
{
  CableType type{};
  Path<Process::Port> source, sink;
  //! See Cable::order
  int32_t order{};
  //! See Cable::enabled
  bool enabled{true};
  //! For a cable to come back where it was: neither compared nor in the files
  CablePlace place{};

  SCORE_LIB_PROCESS_EXPORT
  friend bool operator==(const CableData& lhs, const CableData& rhs);
};
}
