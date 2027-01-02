#pragma once
#include <score_lib_process_export.h>

class QDrag;
class QPixmap;

namespace Process
{
//! What is dragged, small and beside the pointer: where it goes stays in sight.
SCORE_LIB_PROCESS_EXPORT void setDragPicture(QDrag& drag, const QPixmap& picture);
}
