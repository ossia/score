#pragma once
#include <score_lib_base_export.h>

class QWidget;

namespace score
{
class Document;

/**
 * @brief A widget whose content reaches the score only when the user asks, such
 * as a script, which has to compile. Saving from inside it asks.
 */
class SCORE_LIB_BASE_EXPORT AppliedOnSave
{
public:
  virtual ~AppliedOnSave();

  //! @p saved gets saved whatever comes out of it. A widget of another document,
  //! which a side panel can still show, leaves its own as it is.
  virtual void applyBeforeSave(const Document& saved) = 0;

  //! Applies the one that @p widget is, or is in, if any
  static void applyFrom(QWidget* widget, const Document& saved);
};
}
