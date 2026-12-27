#pragma once
#include <score_lib_process_export.h>

namespace ossia::nodes
{
struct graphics_forward;
}

namespace Execution
{
/**
 * @brief How the textures and geometries that leave an interval reach a window.
 *
 * Implemented by the document plug-in of whoever renders them: what hosts
 * intervals and processes knows nothing of rendering. When there is none, an
 * address set on such an outlet does nothing.
 */
struct SCORE_LIB_PROCESS_EXPORT GraphicsForwarding
{
  virtual ~GraphicsForwarding();
  //! Lives as long as the document
  virtual ossia::nodes::graphics_forward& graphicsForward() noexcept = 0;
};
}
