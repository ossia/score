#pragma once
#include <Process/TimeValue.hpp>

#include <Scenario/Palette/Tool.hpp>

#include <Inspector/InspectorSectionWidget.hpp>

#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>

class QCheckBox;
class QGridLayout;
class QLabel;

namespace Inspector
{
class Layout;
}

namespace Scenario
{
class EditionGrid;
class PlayGrid;
class EditionSettings;
class IntervalInspectorWidget;
class IntervalModel;
class DurationWidget final : public QWidget
{
public:
  //! `held`: by what gives it its place, and says where it starts
  DurationWidget(
      const Scenario::EditionSettings& set, Inspector::Layout& lay,
      IntervalInspectorWidget* parent, bool held = false);

private:
  EditionGrid* m_editingWidget{};
  // PlayGrid* m_playingWidget{};
};
}
