#pragma once
#include <functional>
#include <Process/ProcessMetadata.hpp>
#include <Process/TimeValue.hpp>

#include <score/model/Identifier.hpp>
#include <score/plugins/Interface.hpp>

#include <score_lib_process_export.h>

class QColor;
class QGraphicsItem;
class QPainter;
class QRectF;
class QObject;
class QMimeData;
struct VisitorVariant;
namespace score
{
class Command;
struct DocumentContext;
class ResizeableItem;
}
namespace Process
{
class LayerPresenter;
class HeaderDelegate;
class FooterDelegate;
class LayerView;
class MiniLayer;
class ProcessModel;
struct Preset;
struct Context;

/**
 * @brief The ProcessFactory class
 *
 * Interface to make processes, like Scenario, Automation...
 */
class SCORE_LIB_PROCESS_EXPORT ProcessModelFactory : public score::InterfaceBase
{
  SCORE_INTERFACE(ProcessModel, "507ae654-f3b8-4aae-afc3-7ab8e1a3a86f")
public:
  ~ProcessModelFactory() override;

  virtual QString prettyName() const noexcept = 0;
  virtual QString category() const noexcept = 0;
  virtual ProcessFlags flags() const noexcept = 0;
  //! Whether what it makes hosts other processes (ProcessModel::asHost)
  virtual bool makesHosts() const noexcept { return false; }
  virtual Descriptor descriptor(QString) const noexcept = 0;
  virtual Descriptor descriptor(const Process::ProcessModel&) const noexcept;

  virtual QString customConstructionData() const noexcept;

  virtual Process::ProcessModel* make(
      const TimeVal& duration, const QString& data, const Id<ProcessModel>& id,
      const score::DocumentContext& ctx, QObject* parent)
      = 0;

  //! What a process that the user adds begins with: `submit` takes the commands, one
  //! after the other, once `proc` is in its interval or in its host. Not for those
  //! which a script, a preset or a copy makes.
  virtual void
  begin(const ProcessModel& proc, const std::function<void(score::Command*)>& submit) const;

  virtual Process::ProcessModel*
  load(const VisitorVariant&, const score::DocumentContext& ctx, QObject* parent)
      = 0;
};

//! Shows @p proc in its document's main view, alone (LayerFactory::makeFullView).
//! The document's view registers how with setFullViewHandler.
SCORE_LIB_PROCESS_EXPORT void showFullView(const ProcessModel& proc);
SCORE_LIB_PROCESS_EXPORT void
setFullViewHandler(std::function<void(const ProcessModel&)> handler);

class SCORE_LIB_PROCESS_EXPORT LayerFactory : public score::InterfaceBase
{
  SCORE_INTERFACE(ProcessModel, "aeee61e4-89aa-42ec-aa33-bf4522ed710b")
public:
  static const constexpr bool ui_interface = true;
  ~LayerFactory() override;

  virtual std::optional<double> recommendedHeight() const noexcept;

  virtual Process::LayerPresenter* makeLayerPresenter(
      const Process::ProcessModel&, Process::LayerView*, const Process::Context& context,
      QObject* parent) const;

  virtual Process::LayerView* makeLayerView(
      const Process::ProcessModel&, const Process::Context& context,
      QGraphicsItem* parent) const;

  virtual Process::MiniLayer*
  makeMiniLayer(const Process::ProcessModel&, QGraphicsItem* parent) const;

  //! The process drawn small in `rect`, as in the overview beside the
  //! timeline, which spans `duration` of it from its start offset: one
  //! loop of it if it loops. See Process::schematicDataRect. By default a block in the colour of its outputs. Called
  //! from Process::paintSchematic.
  virtual void paintSchematic(
      QPainter& p, const Process::ProcessModel&, const QRectF& rect,
      const TimeVal& duration) const;

  //! The main colour the process is drawn with in the timeline; by default,
  //! the colour of what it outputs.
  virtual QColor schematicColor(const Process::ProcessModel&) const;

  virtual score::ResizeableItem* makeItem(
      const Process::ProcessModel&, const Process::Context& ctx,
      QGraphicsItem* parent) const;

  virtual bool hasCodeEditor(
      const Process::ProcessModel& proc,
      const score::DocumentContext& ctx) const noexcept;
  virtual QWidget* makeCodeEditor(
      const Process::ProcessModel&, const score::DocumentContext& ctx,
      QWidget* parent) const;

  virtual QWidget* makeScriptUI(
      Process::ProcessModel&, const score::DocumentContext& ctx, QWidget* parent) const;

  virtual bool hasExternalUI(
      const Process::ProcessModel& proc,
      const score::DocumentContext& ctx) const noexcept;
  virtual QWidget* makeExternalUI(
      Process::ProcessModel&, const score::DocumentContext& ctx, QWidget* parent) const;

  /**
   * The process alone in the main view (its "full view"). By default its
   * layer, filling the view. A temporal full view gets the time ruler, zoom
   * and play bar of the interval the process is in, and shows the process's
   * whole duration; a non-temporal one fills the view, without rulers.
   *
   * By default processes with a time axis and hosts have one. A process
   * that does not depend on time has one when its factory says so and gives
   * it a layer or an editor that shows more than its node does.
   */
  virtual bool hasFullView(const Process::ProcessModel&) const noexcept;
  virtual bool fullViewIsTemporal(const Process::ProcessModel&) const noexcept;
  //! By default makeLayerView.
  virtual Process::LayerView* makeFullView(
      const Process::ProcessModel&, const Process::Context& context,
      QGraphicsItem* parent) const;
  //! By default makeLayerPresenter.
  virtual Process::LayerPresenter* makeFullViewPresenter(
      const Process::ProcessModel&, Process::LayerView*, const Process::Context& context,
      QObject* parent) const;
  //! Widgets around the full view (tools, banks, panels), made once it
  //! exists; none by default. The main view owns them.
  struct FullViewWidgets
  {
    QWidget* top{};
    QWidget* side{};
  };
  virtual FullViewWidgets makeFullViewWidgets(
      Process::ProcessModel&, const Process::Context& context,
      Process::LayerPresenter& fullView) const;

  //! What is dropped on a node of the process and not taken by its layer. When
  //! this is false, the default, the process is replaced by what is dropped.
  virtual bool dropOnNode(
      const Process::ProcessModel&, const QMimeData& mime,
      const score::DocumentContext& ctx) const;

  virtual HeaderDelegate* makeHeaderDelegate(
      const ProcessModel& model, const Process::Context& ctx,
      QGraphicsItem* parent) const;
  virtual FooterDelegate*
  makeFooterDelegate(const ProcessModel& model, const Process::Context& ctx) const;

  bool matches(const Process::ProcessModel& p) const;
  virtual bool matches(const UuidKey<Process::ProcessModel>&) const = 0;
};
}
