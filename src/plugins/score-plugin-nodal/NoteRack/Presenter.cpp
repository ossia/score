#include "Presenter.hpp"

#include <Process/DragPicture.hpp>
#include <Process/ProcessFactory.hpp>
#include <Process/ProcessList.hpp>
#include <Process/ProcessMetadata.hpp>
#include <Process/ProcessMimeSerialization.hpp>

#include <Scenario/Commands/CommandAPI.hpp>
#include <Scenario/DialogWidget/PickProcess.hpp>

#include <Library/PresetItemModel.hpp>
#include <Library/PresetSaving.hpp>
#include <Library/ProcessPicker.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>
#include <score/selection/SelectionDispatcher.hpp>
#include <score/tools/Bind.hpp>
#include <score/tools/ProjectClipboard.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QApplication>
#include <QCursor>
#include <QDrag>
#include <QFileDialog>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QMainWindow>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QStatusTipEvent>

#include <EffectSequencer/LibraryPreset.hpp>
#include <EffectSequencer/LaneChain.hpp>
#include <NoteRack/Commands/NoteRackCommands.hpp>
#include <NoteRack/Layer.hpp>
#include <NoteRack/View.hpp>
#include <Nodal/Process.hpp>

namespace NoteRack
{
//! For a pad: what notes play and that sounds
static int suitsPad(const Process::Descriptor& d)
{
  return d.inlets && ossia::contains(*d.inlets, Process::PortType::Midi) && d.outlets
         && ossia::contains(*d.outlets, Process::PortType::Audio);
}

std::optional<DropFill> Presenter::askFill(int there) const
{
  QMenu menu;
  menu.addSection(
      there == 1 ? tr("A pad has something already")
                 : tr("%1 pads have something already").arg(there));
  menu.addAction(tr("Replace"))->setData(int(DropFill::Replace));
  menu.addAction(tr("Fill the empty pads only"))->setData(int(DropFill::EmptyPads));
  menu.addSeparator();
  menu.addAction(tr("Cancel"));
  if(const auto act = menu.exec(QCursor::pos()); act && act->data().isValid())
    return DropFill(act->data().toInt());
  return std::nullopt;
}

static bool isWholePreset(
    const Model& model, const QMimeData& mime, const score::DocumentContext& ctx);

static constexpr auto padsMimeType = "application/x-score-note-rack-pads";

static void showStatus(const score::DocumentContext& ctx, const QString& text)
{
  if(auto win = ctx.app.mainWindow)
  {
    QStatusTipEvent ev{text};
    QCoreApplication::sendEvent(win, &ev);
  }
}

static QString refused(const score::DocumentContext& ctx, const QString& text)
{
  showStatus(ctx, text);
  return text;
}

static QString noSampler(const score::DocumentContext& ctx)
{
  return refused(
      ctx, Presenter::tr("Nothing here can play a sound on a pad: install the Synthimi "
                         "add-on, or drop a preset or an instrument"));
}

static QString nothing(const score::DocumentContext& ctx)
{
  return refused(ctx, Presenter::tr("Nothing here can go on a pad"));
}

namespace
{
//! What is clicked in a menu is done without closing it.
class StaysOpen final : public QObject
{
public:
  explicit StaysOpen(QMenu& menu)
      : QObject{&menu}
  {
  }

  bool eventFilter(QObject* watched, QEvent* event) override
  {
    if(event->type() == QEvent::MouseButtonPress)
      m_pressed = true;
    if(event->type() != QEvent::MouseButtonRelease || !std::exchange(m_pressed, false))
      return false;
    const auto menu = static_cast<QMenu*>(watched);
    const auto action
        = menu->actionAt(static_cast<QMouseEvent*>(event)->position().toPoint());
    if(!action || action->isSeparator() || action->menu())
      return false;
    action->trigger();
    return true;
  }

private:
  bool m_pressed{};
};
}

Presenter::Presenter(
    const Model& model, View* view, const Process::Context& ctx, QObject* parent)
    : LayerPresenter{model, view, ctx, parent}
    , m_model{model}
    , m_view{view}
{
  auto& ongoing = ctx.dispatcher;
  // Not from inside the event: they open something, or this view goes away
  const auto later = [this](auto f) {
    return [this, f](auto... args) {
      QMetaObject::invokeMethod(
          this, [this, f, args...] { (this->*f)(args...); }, Qt::QueuedConnection);
    };
  };
  const auto menuOf = [this](auto fill) {
    return [this, fill](int32_t pad) {
      auto menu = new QMenu{qApp->activeWindow()};
      (this->*fill)(*menu, pad);
      popup(menu);
    };
  };
  m_view->actions = {
      .edit = [this](Pad p) { edit(std::move(p)); },
      .editFinished = [&ongoing] { ongoing.commit(); },
      .editCancelled = [&ongoing] { ongoing.rollback(); },
      .play = [this](int32_t pad, uint8_t velocity) { m_model.play(pad, velocity); },
      .move = [this](int32_t pad, int32_t with, uint8_t note) { move(pad, with, note); },
      .dragOut = later(&Presenter::dragOut),
      .newPad = later(&Presenter::pickFor),
      .addTo = later(&Presenter::pickTo),
      .rename = later(&Presenter::rename),
      .chooseColor = menuOf(&Presenter::fillColorMenu),
      .chooseCuts = menuOf(&Presenter::fillCutsMenu),
      .chooseGate = menuOf(&Presenter::fillGateMenu),
      .chooseOutlets = menuOf(&Presenter::fillOutletsMenu),
      .menu = menuOf(&Presenter::fillPadMenu),
      .split = [this] { layoutGraph(); },
      .canDrop
      = [this](const QMimeData& mime) {
    return canDropOnPads(m_model, mime, m_context.context);
      },
      .droppedPads
      = [this](const QMimeData& mime) {
    return isWholePreset(m_model, mime, m_context.context)
               ? std::vector<std::optional<uint8_t>>{}
               : droppedPads(mime, m_context.context);
      },
      .renameSelected = [this] { rename(m_view->selectedPad()); },
      .muteSelected = [this] { toggleMute(m_view->selectedPad()); },
      .duplicateSelected = [this] { duplicate(m_view->selectedPad()); },
      .open = later(&Presenter::open),
      .selectPort = [this](const Process::Port& port) {
    score::SelectionDispatcher{m_context.context.selectionStack}.select(port);
      }};

  takeEditActions(*m_view);
  ongoing.beforeOtherEdits(*this, [this] {
    if(m_view->inEdit())
      m_view->finishGesture();
  });
  connect(m_view, &View::dropReceived, this, &Presenter::onDrop);
  con(model.selection, &Selectable::changed, m_view, [view = m_view] { view->update(); });
  connect(m_view, &View::padSelected, this, [this](int32_t id) {
    showGraph();
    // By the keys: a click has selected it already
    if(m_view->hasKeyboard())
    {
      const auto pad = m_model.pad(id);
      const auto graph = pad ? m_model.graph(*pad) : nullptr;
      score::SelectionDispatcher{m_context.context.selectionStack}.select(
          graph ? *graph : static_cast<const Process::ProcessModel&>(m_model));
    }
  });
  model.nodes.removing.connect<&Presenter::onChildRemoving>(this);
  model.nodes.mutable_added.connect<&Presenter::watch>(this);
  for(auto& graph : model.nodes)
    watch(graph);
  con(model, &Model::padsChanged, this, [this] {
    showGraph();
    layoutGraph();
  });
}

Presenter::~Presenter()
{
  m_view->finishGesture();
  hideGraph();
}

const Process::ProcessModel& Presenter::selectedAt(QPointF pos) const
{
  const auto h = m_view->hit(pos);
  const auto pad
      = m_model.pad(h.part >= View::Part::Color ? m_view->selectedPad() : h.pad);
  const auto graph = pad ? m_model.graph(*pad) : nullptr;
  return graph ? *graph : m_process;
}

void Presenter::watch(Process::ProcessModel& graph)
{
  const auto update = [view = m_view] { view->update(); };
  con(graph.selection, &Selectable::changed, m_view, update);
  if(auto nodal = qobject_cast<Nodal::Model*>(&graph))
    con(*nodal, &Nodal::Model::innerCablesChanged, m_view, update);
  con(graph, &Process::ProcessModel::inletsChanged, m_view, update);
  con(graph, &Process::ProcessModel::outletsChanged, m_view, update);
  if(auto host = graph.asHost())
  {
    host->childProcesses().mutable_added.connect<&Presenter::onProcessAdded>(this);
    for(auto& child : host->childProcesses())
      onProcessAdded(child);
    host->childProcesses().removed.connect<&Presenter::onProcessRemoved>(this);
  }
}

void Presenter::onProcessAdded(Process::ProcessModel& child)
{
  con(child.metadata(), &score::ModelMetadata::NameChanged, m_view,
      [view = m_view] { view->update(); });
  m_view->update();
}

void Presenter::onProcessRemoved(const Process::ProcessModel&)
{
  m_view->update();
}

void Presenter::hideGraph()
{
  delete m_graph;
  delete m_graphView;
  m_graph = nullptr;
  m_graphView = nullptr;
  m_shown = nullptr;
}

void Presenter::onChildRemoving(const Process::ProcessModel& child)
{
  if(m_shown == &child)
    hideGraph();
}

void Presenter::setWidth(qreal width, qreal)
{
  // The pads are not on the time line: they stay together at its start.
  m_view->setWidth(m_alone ? width : std::min(width, 640.));
  layoutGraph();
}

void Presenter::setHeight(qreal height)
{
  m_view->setHeight(height);
  layoutGraph();
}

void Presenter::putToFront()
{
  m_view->setEnabled(true);
}

void Presenter::putBehind()
{
  m_view->setEnabled(false);
}

void Presenter::on_zoomRatioChanged(ZoomRatio) { }
void Presenter::parentGeometryChanged() { }

double Presenter::minimumAloneHeight() const
{
  return View::minimumAloneHeight();
}

void Presenter::setAlone()
{
  if(std::exchange(m_alone, true))
    return;
  m_view->setAlone(true);
  showGraph();
}

void Presenter::showGraph()
{
  if(!m_alone)
    return;
  const auto pad = m_model.pad(m_view->selectedPad());
  const auto graph = pad ? m_model.graph(*pad) : nullptr;
  if(graph == m_shown)
    return;

  hideGraph();
  m_shown = graph;
  m_model.shownChildChanged();
  if(!graph)
    return;

  const auto& ctx = m_context.context;
  auto factory
      = ctx.app.interfaces<Process::LayerFactoryList>().get(graph->concreteKey());
  if(!factory)
    return;
  m_graphView = factory->makeFullView(*graph, ctx, m_view);
  if(m_graphView)
    m_graph = factory->makeFullViewPresenter(*graph, m_graphView, ctx, this);
  if(!m_graph)
  {
    delete m_graphView;
    m_graphView = nullptr;
    return;
  }
  m_graphView->setFlag(QGraphicsItem::ItemClipsChildrenToShape);
  m_graph->setAlone();
  m_graph->putToFront();
  layoutGraph();
}

void Presenter::layoutGraph()
{
  if(!m_alone)
    return;
  const auto room = m_view->nodesRect();
  if(!m_graphView)
    return;
  m_graphView->setVisible(!room.isEmpty());
  if(room.isEmpty())
    return;
  m_graphView->setPos(room.topLeft());
  m_graph->setWidth(room.width(), room.width());
  m_graph->setHeight(room.height());
}

void Presenter::popup(QMenu* menu)
{
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->popup(QCursor::pos());
}

void Presenter::showPad(int32_t id)
{
  if(id != 0)
    m_view->selectPad(id);
}

void Presenter::edit(Pad pad)
{
  auto pads = m_model.pads();
  const auto it = ossia::find_if(pads, [&](auto& p) { return p.id == pad.id; });
  if(it == pads.end())
    return;
  *it = std::move(pad);
  m_context.context.dispatcher.submit<EditPads>(m_model, std::move(pads));
}

template <typename F>
auto Presenter::padEdit(int32_t id, F f)
{
  return [this, id, f] {
    const auto found = m_model.pad(id);
    if(!found)
      return;
    auto pad = *found;
    f(pad);
    setPad(m_model, std::move(pad), m_context.context);
  };
}

void Presenter::toggleMute(int32_t id)
{
  padEdit(id, [](Pad& p) { p.mute = !p.mute; })();
}

void Presenter::move(int32_t id, int32_t with, uint8_t note)
{
  const auto pad = m_model.pad(id);
  if(!pad)
    return;
  if(m_model.pad(with))
  {
    swapNotes(m_model, id, with, m_context.context);
  }
  else
  {
    auto p = *pad;
    p.note = note;
    setPad(m_model, std::move(p), m_context.context);
  }
  showPad(id);
}

void Presenter::rename(int32_t id)
{
  m_view->editName(id, [this, id](const QString& t) {
    const auto pad = m_model.pad(id);
    if(pad && t != m_model.padName(*pad))
      padEdit(id, [&](Pad& p) { p.name = t; })();
  });
}

void Presenter::open(int32_t id)
{
  const auto pad = m_model.pad(id);
  if(const auto graph = pad ? m_model.graph(*pad) : nullptr)
    Process::showFullView(*graph);
}

std::unique_ptr<QMimeData> Presenter::padPreset(int32_t id) const
{
  const auto pad = m_model.pad(id);
  if(!pad)
    return {};
  auto mime = std::make_unique<QMimeData>();
  mime->setData(
      score::mime::processpreset(), savePad(m_model, id, m_context.context).toJson());
  mime->setData(Library::PresetItemModel::newPresetMime, Library::newPresetData(m_model));
  mime->setText(m_model.padName(*pad));
  return mime;
}

void Presenter::dragOut(int32_t id)
{
  auto mime = padPreset(id);
  if(!mime)
    return;
  // What it goes to can take this view away
  auto drag = new QDrag{qApp->activeWindow() ? (QObject*)qApp->activeWindow() : qApp};
  const auto r = m_view->rect({View::Part::Pad, m_model.pad(id)->note, id});
  if(const auto scene = m_view->scene(); scene && !r.isEmpty())
  {
    const qreal dpr = qApp->devicePixelRatio();
    QPixmap picture{(r.size() * dpr).toSize()};
    picture.setDevicePixelRatio(dpr);
    picture.fill(Qt::transparent);
    QPainter p{&picture};
    p.setOpacity(0.7);
    scene->render(&p, QRectF{{}, r.size()}, m_view->mapRectToScene(r));
    p.end();
    Process::setDragPicture(*drag, picture);
  }
  drag->setMimeData(mime.release());
  drag->exec(Qt::CopyAction);
}

void Presenter::copyPad(int32_t id)
{
  auto mime = std::make_unique<QMimeData>();
  mime->setData(padsMimeType, copyPads(m_model, {id}, m_context.context));
  score::copyToClipboard(std::move(mime), m_context.context);
}

bool Presenter::copy()
{
  if(!m_view->hasKeyboard())
    return false;
  if(const auto id = m_view->selectedPad(); id != 0 && !m_view->inGesture())
    copyPad(id);
  return true;
}

bool Presenter::cut()
{
  return copy() && remove();
}

bool Presenter::paste()
{
  if(!m_view->hasKeyboard())
    return false;
  if(m_view->inGesture())
    return true;
  const score::CopiedObjects mime{m_context.context};
  if(!mime->hasFormat(padsMimeType))
    return false;
  // Where the empty place is chosen, or after the pad that is
  std::optional<uint8_t> note = m_view->selectedPlace();
  if(const auto pad = m_model.pad(m_view->selectedPad()))
    note = pad->note;
  const auto made
      = pastePads(m_model, -1, mime->data(padsMimeType), m_context.context, note);
  if(!made.empty())
    showPad(made.front());
  return true;
}

bool Presenter::remove()
{
  if(!m_view->hasKeyboard())
    return false;
  if(const auto id = m_view->selectedPad(); id != 0 && !m_view->inGesture())
  {
    const auto pad = m_model.pad(id);
    const int place = pad ? pad->note : -1;
    removePad(m_model, id, m_context.context);
    // A key held down does not remove them all
    m_view->selectPlace(place);
  }
  return true;
}

bool Presenter::selectAll()
{
  return m_view->hasKeyboard();
}

bool Presenter::deselectAll()
{
  if(!m_view->inGesture())
    return false;
  m_view->cancelGesture();
  return true;
}

void Presenter::duplicate(int32_t id)
{
  const auto& pads = m_model.pads();
  const auto it = ossia::find_if(pads, [&](auto& p) { return p.id == id; });
  if(it == pads.end())
    return;
  const auto made = pastePads(
      m_model, int(it - pads.begin()) + 1,
      copyPads(m_model, {id}, m_context.context), m_context.context);
  if(!made.empty())
    showPad(made.front());
}

void Presenter::toggleOutlet(int32_t pad, Process::PortType type)
{
  if(m_model.outletList().own(pad, type))
    removePadOutlet(m_model, pad, type, m_context.context);
  else
    addPadOutlet(m_model, pad, type, m_context.context);
}

void Presenter::addPicked(std::optional<uint8_t> note, const Library::PickedProcess& p)
{
  const auto& ctx = m_context.context;
  const uint8_t at = note.value_or(m_model.freeNote());
  Scenario::Command::Macro m{new AddPadMacro, ctx};
  const int32_t id
      = p.preset && isPadPreset(*p.preset)
            ? loadPad(m, m_model, 0, note, *p.preset)
            : placeInNewPad(m, m_model, at, EffectSequencer::fromPicker(p), ctx);
  if(id != 0)
    m.commit();
  showPad(id);
}

void Presenter::addPickedTo(int32_t pad, const Library::PickedProcess& p)
{
  const auto& ctx = m_context.context;
  if(p.preset && isPadPreset(*p.preset))
  {
    // In its place, as when it is dropped there
    Scenario::Command::Macro m{new InsertInPadMacro, ctx};
    if(loadPad(m, m_model, pad, std::nullopt, *p.preset) != 0)
      m.commit();
  }
  else
    placeInPad(m_model, pad, EffectSequencer::fromPicker(p), ctx);
  showGraph();
}

void Presenter::addFile(PadPlace at, const QString& file)
{
  QMimeData mime;
  mime.setUrls({QUrl::fromLocalFile(file)});
  dropAt(at, mime);
}

void Presenter::askFile(PadPlace at)
{
  const auto& ctx = m_context.context;
  const QPointer self{this};
  const auto file = QFileDialog::getOpenFileName(
      qApp->activeWindow(), tr("Sound file"), {}, soundFilter(ctx));
  if(self && !file.isEmpty())
    addFile(at, file);
}

void Presenter::pick(
    PadPlace at, std::function<void(const Library::PickedProcess&)> picked)
{
  const auto& app = m_context.context.app;
  Library::PickerOptions options{.first = suitsPad};
  if(!soundFilter(m_context.context).isEmpty())
    options.other = Library::OtherChoice{
        tr("Sound file..."), Process::getCategoryIcon(QStringLiteral("Audio")),
        [self = QPointer{this}, at] {
      if(self)
        self->askFile(at);
    }};
  Scenario::pickProcess(
      app, Process::ProcessFlags::SupportsTemporal, std::move(picked),
      std::move(options));
  focusAfterPicker();
}

void Presenter::pickFor(std::optional<uint8_t> note)
{
  pick({.note = note}, [self = QPointer{this}, note](const Library::PickedProcess& p) {
    if(self)
      self->addPicked(note, p);
  });
}

void Presenter::pickTo(int32_t pad)
{
  pick({.pad = pad}, [self = QPointer{this}, pad](const Library::PickedProcess& p) {
    if(self)
      self->addPickedTo(pad, p);
  });
}

void Presenter::focusAfterPicker()
{
  if(const auto picker = QApplication::activePopupWidget())
    connect(picker, &QObject::destroyed, m_view, [view = m_view] {
      if(const auto shown = view->scene() ? view->scene()->views() : QList<QGraphicsView*>{};
         !shown.empty())
        shown.front()->setFocus(Qt::PopupFocusReason);
      view->setFocus(Qt::PopupFocusReason);
    }, Qt::QueuedConnection);
}

std::optional<int>
Presenter::askSource(const std::vector<const Process::ProcessModel*>& sources) const
{
  QMenu menu;
  menu.addSection(tr("What does it replace?"));
  for(int i = 0; i < std::ssize(sources); i++)
  {
    const auto& meta = sources[i]->metadata();
    menu.addAction(meta.touchedName() ? meta.getName() : sources[i]->prettyShortName())
        ->setData(i);
  }
  menu.addSeparator();
  menu.addAction(tr("Nothing: add it to the pad"))->setData(-1);
  if(const auto act = menu.exec(QCursor::pos()))
    return act->data().toInt();
  return std::nullopt;
}

static bool isWholePreset(
    const Model& model, const QMimeData& mime, const score::DocumentContext& ctx)
{
  if(!mime.hasFormat(score::mime::processpreset()))
    return false;
  const auto preset = Process::Preset::fromJson(
      ctx.app.interfaces<Process::ProcessFactoryList>(),
      mime.data(score::mime::processpreset()));
  return preset && preset->key.key == Metadata<ConcreteKey_k, Model>::get()
         && !isPadPreset(*preset);
}

bool dropOnRack(
    const Model& model, const QMimeData& mime, const score::DocumentContext& ctx)
{
  if(isWholePreset(model, mime, ctx) || !canDropOnPads(model, mime, ctx))
    return false;
  dropOnPads(
      model, {}, mime, ctx,
      {.choose = Process::dropChooserMenu(ctx),
       .noSampler = [&ctx] { noSampler(ctx); },
       .nothing = [&ctx] { nothing(ctx); }});
  return true;
}

void Presenter::onDrop(const QPointF& pos, const QMimeData& mime)
{
  const auto& ctx = m_context.context;
  if(isWholePreset(m_model, mime, ctx))
  {
    handlePresetDrop(pos, mime);
    return;
  }
  dropAt(m_view->placeAt(pos), mime);
}

void Presenter::dropAt(PadPlace at, const QMimeData& mime)
{
  const auto& ctx = m_context.context;
  const QPointer self{this};
  dropOnPads(
      m_model, at, mime, ctx,
      {.choose = Process::dropChooserMenu(ctx),
       .chooseSource =
           [self](const auto& sources) {
    return self ? self->askSource(sources) : std::nullopt;
           },
       .chooseFill =
           [self](int there) { return self ? self->askFill(there) : std::nullopt; },
       .made =
           [self](int32_t id) {
    if(self)
      self->showPad(id);
           },
       .noSampler = [self] {
         if(self)
           self->m_view->setMessage(noSampler(self->m_context.context));
       },
       .nothing = [self] {
         if(self)
           self->m_view->setMessage(nothing(self->m_context.context));
       },
       .byName = m_view->dropsByName()});
}

void Presenter::fillColorMenu(QMenu& menu, int32_t id)
{
  menu.addAction(tr("None"), this, padEdit(id, [](Pad& p) { p.color = {}; }));
  for(const auto& [color, name] : score::Skin::instance().getDefaultPaletteColors())
  {
    QPixmap swatch{14, 14};
    swatch.fill(color);
    if(const auto c = score::ColorRef::ColorFromString(name))
      menu.addAction(swatch, name, this, padEdit(id, [c = *c](Pad& p) { p.color = c; }));
  }
}

void Presenter::fillCutsMenu(QMenu& menu, int32_t id)
{
  const auto pad = m_model.pad(id);
  if(!pad)
    return;
  auto itself = menu.addAction(
      tr("Itself"), this, padEdit(id, [](Pad& p) { p.cutsItself = !p.cutsItself; }));
  itself->setCheckable(true);
  auto none
      = menu.addAction(tr("No other pad"), this, padEdit(id, [](Pad& p) { p.cuts = {}; }));
  auto each = menu.addAction(tr("Cut each other"), this, [this, id] {
    if(auto pads = cutEachOther(m_model.pads(), id); pads != m_model.pads())
      CommandDispatcher<>{m_context.context.commandStack}.submit<EditPads>(
          m_model, std::move(pads));
  });
  menu.addSeparator();

  std::vector<const Pad*> others;
  others.reserve(m_model.pads().size());
  for(auto& p : m_model.pads())
    if(p.id != id)
      others.push_back(&p);
  std::ranges::stable_sort(others, {}, [](auto p) { return p->note; });
  for(const auto other : others)
  {
    auto act = menu.addAction(
        QStringLiteral("%1  %2").arg(noteName(other->note), m_model.padName(*other)),
        this, padEdit(id, [cut = other->id](Pad& p) {
      if(ossia::contains(p.cuts, cut))
        ossia::remove_erase(p.cuts, cut);
      else
        p.cuts.push_back(cut);
    }));
    act->setCheckable(true);
    act->setData(other->id);
  }

  const auto update = [this, id, itself, none, each, &menu] {
    const auto pad = m_model.pad(id);
    if(!pad)
      return;
    itself->setChecked(pad->cutsItself);
    none->setEnabled(!pad->cuts.empty());
    each->setEnabled(cutEachOther(m_model.pads(), id) != m_model.pads());
    for(auto act : menu.actions())
      if(const auto other = act->data(); other.isValid())
        act->setChecked(ossia::contains(pad->cuts, other.toInt()));
  };
  update();
  con(m_model, &Model::padsChanged, &menu, update);
  // Several are chosen: it closes with Escape or a click beside it
  menu.installEventFilter(new StaysOpen{menu});
}

void Presenter::fillGateMenu(QMenu& menu, int32_t id)
{
  const auto pad = m_model.pad(id);
  if(!pad)
    return;
  const auto add = [&](const QString& text, std::optional<Gate> gate) {
    auto act
        = menu.addAction(text, this, padEdit(id, [gate](Pad& p) { p.gate = gate; }));
    act->setCheckable(true);
    act->setChecked(pad->gate == gate);
  };
  add(tr("As the rack: %1").arg(gateName(m_model.gate())), std::nullopt);
  for(const auto gate : {Gate::Hold, Gate::Toggle})
    add(gateName(gate), gate);
  menu.addSeparator();
  fillRackGateMenu(*menu.addMenu(tr("For the rack")));
}

void Presenter::fillRackGateMenu(QMenu& menu)
{
  for(const auto gate : {Gate::Hold, Gate::Toggle})
  {
    auto act = menu.addAction(gateName(gate), this, [this, gate] {
      if(gate != m_model.gate())
        CommandDispatcher<>{m_context.context.commandStack}.submit(
            new SetGate{m_model, gate});
    });
    act->setCheckable(true);
    act->setChecked(m_model.gate() == gate);
  }
}

void Presenter::fillOutletsMenu(QMenu& menu, int32_t id)
{
  const auto pad = m_model.pad(id);
  if(!pad)
    return;
  for(const auto type : outputTypes)
  {
    const bool own = m_model.outletList().own(id, type);
    if(!own && !m_model.makes(*pad, type))
      continue;
    auto act = menu.addAction(
        mainOutletName(type), this, [this, id, type] { toggleOutlet(id, type); });
    act->setCheckable(true);
    act->setChecked(own);
  }
}

void Presenter::fillPadMenu(QMenu& menu, int32_t id)
{
  const auto pad = m_model.pad(id);
  if(!pad)
    return;
  const auto check = [](QAction* act, bool on) {
    act->setCheckable(true);
    act->setChecked(on);
  };
  menu.addAction(tr("Choose a process for the pad..."), this, [this, id] { pickTo(id); });
  if(!m_alone && m_model.graph(*pad))
    menu.addAction(tr("Open the graph of the pad"), this, [this, id] { open(id); });
  menu.addAction(tr("Rename the pad"), QKeySequence{Qt::Key_F2}, this, [this, id] { rename(id); });
  fillColorMenu(*menu.addMenu(tr("Color")), id);
  fillCutsMenu(*menu.addMenu(tr("Cuts")), id);
  check(
      menu.addAction(
          tr("Mute"), QKeySequence{Qt::Key_M}, this, [this, id] { toggleMute(id); }),
      pad->mute);
  check(
      menu.addAction(tr("Solo"), this, padEdit(id, [](Pad& p) { p.solo = !p.solo; })),
      pad->solo);
  fillGateMenu(*menu.addMenu(tr("Hold or toggle")), id);
  if(m_model.makes(*pad, Process::PortType::Texture)
     || m_model.makes(*pad, Process::PortType::Geometry))
    check(
        menu.addAction(
            tr("Its images follow the time of the score"), this,
            padEdit(id, [](Pad& p) { p.runsFreely = !p.runsFreely; })),
        pad->runsFreely);

  auto outlets = menu.addMenu(tr("Own outlet"));
  fillOutletsMenu(*outlets, id);
  outlets->setEnabled(!outlets->isEmpty());

  menu.addSeparator();
  menu.addAction(tr("Copy the pad"), QKeySequence::Copy, this, [this, id] {
    copyPad(id);
  });
  menu.addAction(
      tr("Duplicate the pad"), QKeySequence{Qt::CTRL | Qt::Key_D}, this,
      [this, id] { duplicate(id); });
  menu.addAction(tr("Save the pad in the library"), this, [this, id] {
    const auto& ctx = m_context.context;
    EffectSequencer::saveToLibrary(savePad(m_model, id, ctx), m_model, ctx);
  });
  menu.addAction(tr("Remove the pad"), QKeySequence::Delete, this, [this, id] {
    removePad(m_model, id, m_context.context);
  });
}

void Presenter::fillAddMenu(QMenu& menu, std::optional<uint8_t> note)
{
  menu.addAction(tr("Add a pad..."), this, [this, note] { pickFor(note); });
  menu.addAction(tr("Add an empty pad"), this, [this, note] {
    showPad(addPad(
        m_model, -1, note.value_or(m_model.freeNote()), m_context.context));
  });
  const score::CopiedObjects mime{m_context.context};
  if(!mime->hasFormat(padsMimeType))
    return;
  menu.addAction(
      tr("Paste the pad"), this, [this, note, copy = mime->data(padsMimeType)] {
    const auto& ctx = m_context.context;
    const auto made = pastePads(m_model, -1, copy, ctx, note);
    if(!made.empty())
      showPad(made.front());
  });
}

void Presenter::fillContextMenu(
    QMenu& menu, QPoint pos, QPointF scenepos, const Process::LayerContextMenuManager& m)
{
  LayerPresenter::fillContextMenu(menu, pos, scenepos, m);
  const auto h = m_view->hit(m_view->mapFromScene(scenepos));
  const auto id = h.part >= View::Part::Color ? m_view->selectedPad() : h.pad;
  if(m_model.pad(id))
  {
    m_view->selectPad(id);
    if(const auto level = View::levelOf(h.part))
    {
      const auto& pad = *m_model.pad(id);
      Process::addLevelAction(
          menu, *m_view, m_view->rect(h), *level,
          *level == Process::Level::Pan ? pad.pan : pad.volume,
          [this, id, level = *level](double value) {
        if(m_view->selectedPad() == id && !m_view->inGesture())
          m_view->enterLevel(level, value);
      });
      menu.addSeparator();
    }
    fillPadMenu(menu, id);
    menu.addSeparator();
    fillAddMenu(menu, std::nullopt);
  }
  else
  {
    fillAddMenu(
        menu, h.part == View::Part::Pad ? std::optional{uint8_t(h.index)} : std::nullopt);
    menu.addSeparator();
    fillRackGateMenu(*menu.addMenu(tr("Hold or toggle")));
  }
}
}
