#pragma once
#include <score/model/path/ObjectPath.hpp>

#include <QWidget>

#include <score_plugin_scenario_export.h>

#include <verdigris>

class QHBoxLayout;
namespace Process
{
class ProcessModel;
}
namespace score
{
struct DocumentContext;
}
namespace Scenario
{
class IntervalModel;

/**
 * @brief Clickable path of the interval, or process, shown in the central view.
 *
 * Lives in the navigation bar of the document, above the central views:
 * it is available whatever the central view shows (timeline, nodal display,
 * a code editor, a process UI...).
 */
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT AddressBarWidget final : public QWidget
{
  W_OBJECT(AddressBarWidget)
public:
  explicit AddressBarWidget(
      const score::DocumentContext& ctx, QWidget* parent = nullptr);
  ~AddressBarWidget() override;

  void setTargetObject(ObjectPath&& path);

public:
  void intervalSelected(IntervalModel* itv)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_TEST_EXPORT, intervalSelected, itv)
  //! A process step: to be shown alone.
  void processSelected(Process::ProcessModel* proc)
      E_SIGNAL(SCORE_PLUGIN_SCENARIO_TEST_EXPORT, processSelected, proc)

  //! The whole path; as narrow as an ellipsis and the last interval: the
  //! path is elided from its root end when the row is short
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

protected:
  void resizeEvent(QResizeEvent* ev) override;
  void showEvent(QShowEvent* ev) override;

private:
  void clear();
  //! Hides the entries nearest the root that do not fit, behind an ellipsis
  void elide();

  const score::DocumentContext& m_ctx;
  QHBoxLayout* m_layout{};
  QWidget* m_ellipsis{};
  std::vector<QWidget*> m_items;
  ObjectPath m_currentPath;
};
}
