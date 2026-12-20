#pragma once
#include <score/plugins/StringFactoryKey.hpp>

#include <QPointer>

#include <score_lib_base_export.h>

class QAction;
class QToolBar;
namespace score
{
/**
 * @brief A toolbar provided by an application plug-in.
 *
 * Owned by \ref ToolbarManager once registered. The main window may reparent
 * and destroy it, so toolbar() returns nullptr once the QToolBar is gone.
 *
 * The row is the Qt::ToolBarArea it goes in. One registered in
 * Qt::NoToolBarArea is a document toolbar: the window does not show it, the
 * documents show its actions with the view they apply to (see
 * setShownInViews).
 */
class SCORE_LIB_BASE_EXPORT Toolbar
{
public:
  Toolbar(QToolBar* tb, StringKey<Toolbar> key, int defaultRow, int defaultCol);

  QToolBar* toolbar() const;

  StringKey<Toolbar> key() const;

  int row() const;
  int column() const;

private:
  QPointer<QToolBar> m_impl{};
  StringKey<Toolbar> m_key;

  // If a row is used, it goes next
  // Maybe it should be a list instead ?
  int m_row = 0;
  int m_col = 0;
};

//! The views of a document that an action of a document toolbar applies to:
//! bit i for the i-th mode of the document's own view (Timeline, Nodes for a
//! scenario), otherViews for the views its processes open (code editors...).
//! Every view when never set.
SCORE_LIB_BASE_EXPORT void setShownInViews(QAction* act, unsigned views);
SCORE_LIB_BASE_EXPORT unsigned shownInViews(const QAction* act) noexcept;
inline constexpr unsigned otherViews = 1u << 31;
inline constexpr unsigned allViews = ~0u;
}
