#pragma once
#include <ossia/detail/small_vector.hpp>

#include <score_lib_process_export.h>

#include <cstdint>
#include <optional>

class QObject;
namespace Process
{
class Outlet;

//! What holds things whose pictures can go to the same window: a process that
//! has lanes, clips... A host is one by default, for its children.
struct SCORE_LIB_PROCESS_EXPORT PictureStack
{
  virtual ~PictureStack();

  //! Where one of them, or an outlet of its own, stands among the others: the
  //! highest is above. None for an outlet that is above all of them.
  virtual std::optional<int64_t> pictureRank(const QObject& object) const noexcept = 0;
};

/**
 * Where what leaves by an outlet stands in the whole document: of two places,
 * the greater is above. What a process sends out itself is above what sends
 * from inside of it.
 */
using PicturePlace = ossia::small_vector<int64_t, 24>;
SCORE_LIB_PROCESS_EXPORT PicturePlace picturePlace(const Outlet& outlet);
}
