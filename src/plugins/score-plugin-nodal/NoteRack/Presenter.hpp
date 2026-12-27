#pragma once
#include <Process/LayerPresenter.hpp>

#include <NoteRack/PadDrop.hpp>
#include <NoteRack/Process.hpp>

#include <nano_observer.hpp>

class QMenu;
namespace Library
{
struct PickedProcess;
}
namespace NoteRack
{
class View;

//! Shown alone, the graph of the selected pad is under the pads.
class SCORE_PLUGIN_NODAL_EXPORT Presenter final
    : public Process::LayerPresenter
    , public Nano::Observer
{
public:
  Presenter(
      const Model& model, View* view, const Process::Context& ctx, QObject* parent);
  ~Presenter() override;

  void setWidth(qreal width, qreal defaultWidth) override;
  void setHeight(qreal height) override;
  void putToFront() override;
  void putBehind() override;
  void on_zoomRatioChanged(ZoomRatio) override;
  void parentGeometryChanged() override;
  void setAlone() override;
  double minimumAloneHeight() const override;

  void fillContextMenu(
      QMenu&, QPoint pos, QPointF scenepos,
      const Process::LayerContextMenuManager&) override;

  //! On the selected pad, as long as the pads are what has the keyboard. While
  //! the mouse edits something they do nothing.
  bool copy() override;
  bool cut() override;
  bool paste() override;
  bool remove() override;
  //! On a pad, or on its name in the bar: what it plays, as in the object tree
  [[nodiscard]] const Process::ProcessModel& selectedAt(QPointF pos) const override;
  bool selectAll() override;
  bool deselectAll() override;

  //! What shows the graph of the selected pad, when shown alone.
  Process::LayerPresenter* graphPresenter() const noexcept { return m_graph; }

  //! A process for a new pad, or one more for the graph of a pad.
  void addPicked(std::optional<uint8_t> note, const Library::PickedProcess& p);
  void addPickedTo(int32_t pad, const Library::PickedProcess& p);
  //! What takes a pad elsewhere: a preset with only this one
  std::unique_ptr<QMimeData> padPreset(int32_t pad) const;
  //! As if it was dropped there.
  void addFile(PadPlace at, const QString& file);

private:
  void onDrop(const QPointF& pos, const QMimeData& mime);
  void dropAt(PadPlace at, const QMimeData& mime);
  void pick(PadPlace at, std::function<void(const Library::PickedProcess&)> picked);
  void askFile(PadPlace at);
  void edit(Pad pad);
  void copyPad(int32_t pad);
  void dragOut(int32_t pad);
  void move(int32_t pad, int32_t with, uint8_t note);
  void rename(int32_t pad);
  void open(int32_t pad);
  void focusAfterPicker();
  void duplicate(int32_t pad);
  void toggleOutlet(int32_t pad, Process::PortType type);
  void pickFor(std::optional<uint8_t> note);
  void pickTo(int32_t pad);
  void showPad(int32_t pad);
  void popup(QMenu* menu);
  std::optional<int>
  askSource(const std::vector<const Process::ProcessModel*>& sources) const;
  std::optional<DropFill> askFill(int there) const;

  void fillPadMenu(QMenu& menu, int32_t pad);
  void fillAddMenu(QMenu& menu, std::optional<uint8_t> note);
  void fillColorMenu(QMenu& menu, int32_t pad);
  void fillCutsMenu(QMenu& menu, int32_t pad);
  void fillGateMenu(QMenu& menu, int32_t pad);
  void fillRackGateMenu(QMenu& menu);
  void fillOutletsMenu(QMenu& menu, int32_t pad);
  template <typename F>
  auto padEdit(int32_t pad, F f);
  void toggleMute(int32_t pad);

  void showGraph();
  void hideGraph();
  void layoutGraph();
  void onChildRemoving(const Process::ProcessModel&);
  //! The name of a pad is the one of what it plays.
  void watch(Process::ProcessModel& graph);
  void onProcessAdded(Process::ProcessModel&);
  void onProcessRemoved(const Process::ProcessModel&);

  const Model& m_model;
  View* m_view{};
  Process::LayerView* m_graphView{};
  Process::LayerPresenter* m_graph{};
  const Process::ProcessModel* m_shown{};
  bool m_alone{};
};
}
