#pragma once
#include <score_lib_base_export.h>

class QObject;
class QKeyEvent;

namespace score
{
/**
 * @brief Return, Enter and Escape go to the single-line editor that has the
 * focus, never to a shortcut.
 *
 * A line edit, a spin box or an editable combo box that has the focus claims
 * these keys (QEvent::ShortcutOverride) for the whole application: Return in a
 * name field finishes the edit instead of stopping the transport. What the
 * editor does not use goes on to its parents as a key press, as a dialog's
 * default button and Escape expect.
 *
 * One event filter on the application, for as long as @p owner lives.
 */
SCORE_LIB_BASE_EXPORT
void claimSingleLineEditorKeys(QObject& owner);

//! Return, Enter or Escape, without modifiers: what a single-line editor claims
SCORE_LIB_BASE_EXPORT
bool isSingleLineEditorKey(const QKeyEvent& e) noexcept;
}
