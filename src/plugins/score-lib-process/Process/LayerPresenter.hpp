#pragma once
#include <Process/ProcessContext.hpp>
#include <Process/ZoomHelper.hpp>

#include <score/model/Identifier.hpp>

#include <QGraphicsItem>

#include <score_lib_process_export.h>

#include <optional>
#include <utility>
#include <vector>

#include <verdigris>
class QMenu;
class QPoint;
class QPointF;
class QMimeData;
namespace Process
{
class ProcessModel;
class LayerContextMenuManager;
class SCORE_LIB_PROCESS_EXPORT GraphicsShapeItem : public QGraphicsItem
{
public:
  using QGraphicsItem::QGraphicsItem;
  ~GraphicsShapeItem() override;
  virtual void setSize(QSizeF sz);
  virtual void on_zoomRatioChanged(ZoomRatio) = 0;

  QRectF boundingRect() const final override;

private:
  QSizeF m_sz{};
};
class SCORE_LIB_PROCESS_EXPORT LayerPresenter : public QObject
{
  W_OBJECT(LayerPresenter)

public:
  LayerPresenter(
      const ProcessModel& model, const LayerView* view, const Context& ctx,
      QObject* parent);
  ~LayerPresenter() override;

  const Process::LayerContext& context() const { return m_context; }

  bool focused() const;
  void setFocus(bool focus);
  virtual void on_focusChanged();

  virtual void setFullView();
  //! The process is shown alone in the main view, not as a layer of a slot.
  virtual void setAlone();
  //! The least height the layer can be given when it is shown alone: the
  //! main view scrolls when it is shorter. 0 when any height does.
  virtual double minimumAloneHeight() const;
  void minimumAloneHeightChanged()
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, minimumAloneHeightChanged)

  //! The main view's Copy, Cut, Paste and Delete, when this layer has the
  //! focus: true when the layer handled them, false to let them act on the
  //! selected objects, the process itself among them.
  virtual bool copy();
  virtual bool cut();
  virtual bool paste();
  virtual bool remove();
  //! Whether they act on this object when it is selected: it is in the process,
  //! or in another one which is edited along with it.
  [[nodiscard]] virtual bool edits(const QObject& selected) const;
  //! The main view's Select all and Escape, the same way.
  virtual bool selectAll();
  virtual bool deselectAll();

  //! In an open clip, whose handles are over the layers: they only take the mouse
  //! where takesMouse says no, and the nearest of what is under it is taken.
  void setContentFirst(bool) noexcept;
  [[nodiscard]] bool contentFirst() const noexcept { return m_contentFirst; }
  //! Whether something of the content would be taken there, rather than its
  //! background
  [[nodiscard]] virtual bool takesMouse(QPointF scenePos) const;

  virtual void setWidth(qreal width, qreal defaultWidth) = 0;
  //! There is something to see and edit after the duration of the process: the
  //! start offset, which moves the view back, is added to its width.
  [[nodiscard]] virtual bool goesOnAfterEnd() const noexcept { return false; }
  virtual void setHeight(qreal height) = 0;
  //! Where a take recorded in the process between these dates is shown while it
  //! records: its top and its height in the view. None: over all of the view.
  [[nodiscard]] virtual std::optional<std::pair<double, double>>
  takeRow(const TimeVal& start, const TimeVal& end) const;

  virtual void putToFront() = 0;
  virtual void putBehind() = 0;

  virtual void on_zoomRatioChanged(ZoomRatio) = 0;
  virtual void parentGeometryChanged() = 0;

  const ProcessModel& model() const noexcept;

  virtual void
  fillContextMenu(QMenu&, QPoint pos, QPointF scenepos, const LayerContextMenuManager&);

  virtual GraphicsShapeItem* makeSlotHeaderDelegate();

  static constexpr bool recommendedHeight = false;

public:
  void contextMenuRequested(const QPoint& arg_1, const QPointF& arg_2)
      E_SIGNAL(SCORE_LIB_PROCESS_EXPORT, contextMenuRequested, arg_1, arg_2)

protected:
  //! The menu is only shown for the layer that has the focus, which is given
  //! through the event loop: contextMenuRequested is sent after that.
  void requestContextMenu(const QPoint& pos, const QPointF& scenePos);
  void handlePresetDrop(const QPointF& pt, const QMimeData& mime);
  void handleFileDrop(const QMimeData& mime);
  void requestFocus();
  //! For a view with a selection of its own (steps, pads...): a click in it
  //! selects the process and gives it the keyboard, so that the edit actions come
  //! here, in a slot, a node or alone, and never go to what was selected before.
  void takeEditActions(LayerView& view);
  //! What a click there selects: by default the process
  [[nodiscard]] virtual const ProcessModel& selectedAt(QPointF pos) const;

  Process::LayerContext m_context;
  const Process::ProcessModel& m_process;

private:
  //! The menu acts on the selection: not on one left in the layer that had the
  //! focus. The process, what it holds and what holds it stay selected.
  void deselectOthers();

  bool m_focus{false};
  bool m_contentFirst{false};
};
}

W_REGISTER_ARGTYPE(Process::LayerPresenter*)
