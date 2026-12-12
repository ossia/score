#pragma once
#include <Scenario/Application/Menus/ObjectsActions/EventActions.hpp>
#include <Scenario/Application/Menus/ObjectsActions/IntervalActions.hpp>

#include <score/actions/Action.hpp>
#include <score/actions/Menu.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/model/ObjectEditor.hpp>
#include <score/selection/Selection.hpp>

#include <ossia/detail/json.hpp>
namespace Process
{
class LayerPresenter;
}
namespace Scenario
{
struct Point;
class ScenarioApplicationPlugin;
class ScenarioDocumentModel;
class ScenarioDocumentPresenter;
class ScenarioPresenter;
class SCORE_PLUGIN_SCENARIO_EXPORT ObjectMenuActions final : public QObject
{
public:
  explicit ObjectMenuActions(ScenarioApplicationPlugin* parent);

  void makeGUIElements(score::GUIElements& ref);
  void setupContextMenu(Process::LayerContextMenuManager& ctxm);

  CommandDispatcher<> dispatcher() const;

  auto appPlugin() const { return m_parent; }

private:
  void copySelectedElementsToJson(JSONReader& r);
  void removeSelectedElements(score::RemovalLinks links);
  void cutSelectedElementsToJson(JSONReader& r);

  void pasteElements(QPoint);
  void pasteElements();

  void pasteElements(const rapidjson::Value& obj, const Scenario::Point& origin);
  void pasteElementsAfter(const rapidjson::Value& obj);
  void writeJsonToSelectedElements(const rapidjson::Value& obj);

  bool isFocusingScenario() const noexcept;

  //! The layer having the focus in the main view, when what is selected is
  //! its process or in it: it then takes copy, cut, paste and remove first.

  Process::LayerPresenter* focusedLayer() const noexcept;
  //! Whether the selection is the process shown alone in the main view.
  bool selectsShownProcess(const score::Document& doc) const;

  ScenarioDocumentModel* getScenarioDocModel() const;
  ScenarioDocumentPresenter* getScenarioDocPresenter() const;
  ScenarioApplicationPlugin* m_parent{};

  EventActions m_eventActions;
  IntervalActions m_cstrActions;

  QAction* m_removeElements{};
  QAction* m_removeElementsAndCables{};
  QAction* m_copyContent{};
  QAction* m_cutContent{};
  QAction* m_pasteElements{};
  QAction* m_pasteElementsAfter{};
  QAction* m_elementsToJson{};
  QAction* m_saveSnippet{};
  QAction* m_mergeTimeSyncs{};
  QAction* m_mergeEvents{};
  QAction* m_encapsulate{};
  QAction* m_decapsulate{};
  QAction* m_duplicate{};

  QAction* m_selectAll{};
  QAction* m_deselectAll{};
  QAction* m_selectTop{};
  QAction* m_goToParent{};
};
}
