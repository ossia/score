#pragma once
#include <Process/LayerPresenter.hpp>
#include <Process/LayerView.hpp>

#include <verdigris>

class QAction;
namespace score
{
class QGraphicsDraggablePixmap;
class QGraphicsPixmapButton;
class QGraphicsPixmapToggle;
}
class QMenu;
namespace Process
{

class SCORE_LIB_PROCESS_EXPORT EffectLayerView : public Process::LayerView
{
public:
  explicit EffectLayerView(QGraphicsItem* parent);
  ~EffectLayerView() override;

  void setWidth(qreal width, qreal defaultWidth);

protected:
  qreal m_defaultWidth{};

private:
  void paint_impl(QPainter*) const override;
};

class SCORE_LIB_PROCESS_EXPORT EffectLayerPresenter
    : public Process::LayerPresenter
{
  W_OBJECT(EffectLayerPresenter)
public:
  EffectLayerPresenter(
      const Process::ProcessModel& model, Process::EffectLayerView* view,
      const Process::Context& ctx, QObject* parent);
  ~EffectLayerPresenter() override;

  void setWidth(qreal width, qreal defaultWidth) override;
  void setHeight(qreal val) override;
  void putToFront() override;
  void putBehind() override;
  void on_zoomRatioChanged(ZoomRatio) override;
  void parentGeometryChanged() override;
  void fillContextMenu(
      QMenu& menu, QPoint pos, QPointF scenepos,
      const Process::LayerContextMenuManager&) override;

protected:
  Process::EffectLayerView* m_view{};
};

SCORE_LIB_PROCESS_EXPORT
score::QGraphicsPixmapToggle* makeFoldButton(QGraphicsItem* parent);

SCORE_LIB_PROCESS_EXPORT
QGraphicsItem* makeScriptButton(
    Process::ProcessModel& proc, const score::DocumentContext& ctx, QObject* self,
    QGraphicsItem* parent);

SCORE_LIB_PROCESS_EXPORT
void setupScriptUI(
    Process::ProcessModel& proc, const Process::LayerFactory& factory,
    const score::DocumentContext& ctx, bool show);

SCORE_LIB_PROCESS_EXPORT
void setupScriptUI(
    Process::ProcessModel& proc, const score::DocumentContext& ctx, bool show);

enum class ProcessUIKind
{
  ScriptEditor,
  ExternalUI
};

//! Changes where this process's editor / UI opens (see UIPlacementSettings::names(),
//! an empty name meaning the user's default), moving it if it is open.
SCORE_LIB_PROCESS_EXPORT
void moveProcessUI(
    Process::ProcessModel& proc, const score::DocumentContext& ctx, ProcessUIKind kind,
    const QString& placement);

//! Menu entries to pick the placement of this process's editor / UI
SCORE_LIB_PROCESS_EXPORT
void fillPlacementMenu(
    QMenu& menu, Process::ProcessModel& proc, const score::DocumentContext& ctx,
    ProcessUIKind kind);

SCORE_LIB_PROCESS_EXPORT
void setupExternalUI(
    Process::ProcessModel& proc, const Process::LayerFactory& factory,
    const score::DocumentContext& ctx, bool show);

SCORE_LIB_PROCESS_EXPORT
void setupExternalUI(
    Process::ProcessModel& proc, const score::DocumentContext& ctx, bool show);

SCORE_LIB_PROCESS_EXPORT
QGraphicsItem* makeExternalUIButton(
    Process::ProcessModel& proc, const score::DocumentContext& ctx, QObject* self,
    QGraphicsItem* parent);

//! Shows the process alone in the main view. Null for a process that has no
//! full view.
SCORE_LIB_PROCESS_EXPORT
QGraphicsItem* makeFullViewButton(
    const Process::ProcessModel& proc, const score::DocumentContext& ctx, QObject* self,
    QGraphicsItem* parent);

//! Whether the process can be shown alone in the main view
SCORE_LIB_PROCESS_EXPORT
bool hasFullView(
    const Process::ProcessModel& proc, const score::DocumentContext& ctx) noexcept;

//! See FullViewIcon
SCORE_LIB_PROCESS_EXPORT
score::QGraphicsPixmapButton* makeFullViewButton(QGraphicsItem* parent);

//! In the full view of a process, goes back to what holds it.
SCORE_LIB_PROCESS_EXPORT
QGraphicsItem* makeLeaveFullViewButton(
    const Process::ProcessModel& proc, QObject* self, QGraphicsItem* parent);

SCORE_LIB_PROCESS_EXPORT
score::QGraphicsDraggablePixmap* makePresetButton(
    const Process::ProcessModel& proc, const score::DocumentContext& ctx, QObject* self,
    QGraphicsItem* parent);

SCORE_LIB_PROCESS_EXPORT
void copyProcess(JSONReader& r, const Process::ProcessModel& proc);

//! Serializes the processes for pasting: "Processes", the "Cables" between
//! them, their paths ("ProcessPaths"), the size their nodes are drawn at when
//! folded ("FoldedSizes") and the source document ("OriginDocument")
SCORE_LIB_PROCESS_EXPORT
void copyProcesses(
    JSONReader& r, const std::vector<const Process::ProcessModel*>& processes,
    const score::DocumentContext& ctx);
}
