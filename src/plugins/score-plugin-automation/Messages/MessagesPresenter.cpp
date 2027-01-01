#include "MessagesPresenter.hpp"

#include <Device/Address/AddressSettings.hpp>

#include <Process/Dataflow/NodeItem.hpp>
#include <Process/Focus/FocusDispatcher.hpp>

#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <Automation/AutomationContextMenus.hpp>
#include <Magnetism/MagnetismAdjuster.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/selection/SelectionStack.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <ossia/network/common/destination_qualifiers.hpp>

#include <QApplication>
#include <QClipboard>
#include <QDrag>
#include <QFile>
#include <QFileDialog>
#include <QMainWindow>
#include <QMenu>
#include <QMimeData>
#include <QSaveFile>
#include <QStatusTipEvent>
#include <QTimer>
#include <QUrl>
#include <QWidget>

#include <Messages/LaneTargets.hpp>
#include <Messages/MessagesCommands.hpp>
#include <Messages/MessagesDialog.hpp>
#include <Messages/MessagesView.hpp>

namespace Messages
{
Presenter::Presenter(
    const ProcessModel& layer, View* view, const Process::Context& ctx, QObject* parent)
    : LayerPresenter{layer, view, ctx, parent}
    , m_view{view}
{
  ask = [this](const MessageForm& before, QPoint pos) {
    return askMessage(context().context, before, pos);
  };
  m_view->snap = [this](TimeVal t) { return snapped(t, true); };
  m_targets = new LaneTargets{layer, ctx, this};
  m_view->setTargets(*m_targets);
  putToFront();

  // In a node the menu is opened by the node itself: focusing there too would
  // open a second one over it
  const bool inNode = qobject_cast<Process::NodeItem*>(parent);
  connect(m_view, &View::pressed, this, [this, inNode](QPointF pos) {
    m_cursor = m_view->dateAt(pos.x());
    if(inNode)
      return;
    m_context.context.focusDispatcher.focus(this);
    m_context.context.selectionStack.pushNewSelection(
        {const_cast<Process::ProcessModel*>(&m_process)});
  });
  connect(m_view, &View::dropReceived, this, &Presenter::on_drop);
  // Queued: the scene still uses the view once the event is handled, and a
  // dialog lets it be deleted
  connect(
      m_view, &View::activated, this, &Presenter::activate, Qt::QueuedConnection);
  connect(m_view, &View::moveRequested, this, [this](TimeVal delta, bool copy) {
    submitOver(
        moveMessages(model(), m_view->selection(), delta, copy),
        copy ? 0 : m_view->selection().size());
  });
  connect(m_view, &View::nudgeRequested, this, [this](int pixels) {
    const TimeVal delta{m_view->dateAt(std::abs(pixels)).impl * (pixels < 0 ? -1 : 1)};
    submitOver(
        moveMessages(
            model(), m_view->selection(),
            boundedDelta(model(), m_view->selection(), delta), false),
        m_view->selection().size());
  });
  connect(m_view, &View::dragOutRequested, this, [this] {
    auto* mime = new QMimeData;
    toMimeData(model(), m_view->selection(), *mime);
    // The view can go away before the drag ends
    auto drag = new QDrag{qApp->activeWindow()};
    drag->setMimeData(mime);
    drag->exec(Qt::CopyAction);
  });

  // As the rest of what is selected: elsewhere, it is not anymore
  con(ctx.selectionStack, &score::SelectionStack::currentSelectionChanged, m_view,
      [this](const Selection&, const Selection& now) {
    const IdentifiedObjectAbstract& process = model();
    if(!now.contains(process))
      m_view->select({});
  });
  con(layer, &ProcessModel::messagesChanged, m_view, &View::reload);
  con(layer, &ProcessModel::lanesChanged, this, [this] {
    m_view->reload();
    minimumAloneHeightChanged();
  });
}

Presenter::~Presenter() = default;

void Presenter::setWidth(qreal width, qreal)
{
  m_view->setWidth(width);
}

void Presenter::setHeight(qreal height)
{
  m_view->setHeight(height);
}

void Presenter::putToFront()
{
  m_view->setEnabled(true);
}

void Presenter::putBehind()
{
  m_view->setEnabled(false);
}

void Presenter::on_zoomRatioChanged(ZoomRatio r)
{
  m_view->setZoomRatio(r);
}

void Presenter::parentGeometryChanged() { }

double Presenter::minimumAloneHeight() const
{
  return View::headerHeight + View::minLaneHeight * double(model().lanes().size());
}

bool Presenter::submit(Change c)
{
  return Messages::submit(context().context, model(), std::move(c));
}

bool Presenter::submitOver(Change c, std::size_t moved)
{
  const std::size_t removed = c.removed.size();
  if(!submit(std::move(c)))
    return false;
  if(auto* win = context().context.app.mainWindow; win && removed > moved)
    // What is under the mouse tells its own help when a drag ends
    QTimer::singleShot(50, win, [win, n = int(removed - moved)] {
      QStatusTipEvent ev{tr("%n message(s) replaced", nullptr, n)};
      QCoreApplication::sendEvent(win, &ev);
    });
  return true;
}

TimeVal Presenter::snapped(TimeVal t, bool follows) const
{
  auto& magnetism = const_cast<Process::MagnetismAdjuster&>(
      context().context.app.interfaces<Process::MagnetismAdjuster>());
  const auto found = magnetism.getPosition(&model(), t);
  const auto to = std::max(TimeVal::zero(), found.time);
  // A grid line next to the end is taken for the end
  const auto end = model().playedEnd();
  const bool passes = !end.infinite() && to > end && (t <= end || m_view->x(to) - m_view->x(end) < 5.);
  const auto at = passes ? end : to;
  if(follows)
    magnetism.showLine(&model(), {at, found.snapLine && at == found.time});
  return at;
}

bool Presenter::insert(const QMimeData& mime, TimeVal date)
{
  auto messages = fromMimeData(mime, context().context);
  for(auto& m : messages)
    m.date = m.date + date;
  return submitOver(addMessages(model(), messages));
}

void Presenter::on_drop(QPointF pos, const QMimeData& mime)
{
  const auto date = snapped(m_view->dateAt(pos.x()));
  if(insert(mime, date))
    return;
  const auto lane = m_view->laneAt(pos);
  if(!lane)
    return;
  const auto address = model().lanes()[*lane].address;
  for(const auto& url : mime.urls())
    if(const auto file = url.toLocalFile();
       file.endsWith(QStringLiteral(".values"), Qt::CaseInsensitive))
      importTake(address, file, date);
}

void Presenter::importTake(
    const State::AddressAccessor& addr, const QString& file, TimeVal date)
{
  if(QFile f{file}; f.open(QIODevice::ReadOnly))
    submitOver(addMessages(model(), fromValueTake(f.readAll(), addr, date)));
}

ossia::value Presenter::valueAt(const Lane& lane, TimeVal date) const
{
  const auto& all = model().messages();
  const ossia::value* after{};
  for(const auto& m : all)
  {
    if(m.lane != lane.id)
      continue;
    if(after && m.date > date)
      break;
    after = &m.value;
  }
  if(after)
    return *after;
  ossia::value current;
  if(const auto* node = settingsOf(context().context, lane.address);
     node && lane.address.qualifiers.get().accessors.empty())
    current = node->value;
  return newValue(context().context, lane.address, current);
}

void Presenter::activate(QPointF pos, QPoint screenPos)
{
  // While the dialog is open, playback, scripts and remotes still change the
  // document: this and its messages may go
  const QPointer self{this};
  const auto asker = ask;
  if(const auto i = m_view->messageAt(pos))
  {
    const auto before = model().messages()[*i];
    const auto* lane = model().lane(before.lane);
    if(!lane)
      return;
    const auto after = asker({lane->address, before.date, before.value}, screenPos);
    if(!self || !after)
      return;
    const auto& now = model().messages();
    const auto it = ossia::valid_index(*i, now) && now[*i] == before
                        ? now.begin() + *i
                        : ossia::find(now, before);
    if(it == now.end())
      return;
    const std::vector<int64_t> which{it - now.begin()};
    if(after->date == before.date)
      submit(setValue(model(), which, after->value));
    else
      submitOver(
          exchangeMessages(
              model(), which, {{after->date, after->value, before.lane}}, true),
          1);
    return;
  }

  std::optional form{MessageForm{{}, snapped(m_view->dateAt(pos.x())), {}}};
  if(const auto l = m_view->laneAt(pos))
  {
    const auto& lane = model().lanes()[*l];
    form->address = lane.address;
    form->value = valueAt(lane, form->date);
  }
  if(form->value.get_type() != ossia::val_type::IMPULSE)
    form = asker(*form, screenPos);
  if(self && form)
    submitOver(addMessages(
        model(), {{form->date, State::Message{form->address, form->value}, {}}}));
}

void Presenter::snapshot(TimeVal date)
{
  if(auto* explorer = Explorer::try_deviceExplorerFromContext(context().context))
    submitOver(addState(model(), date, Explorer::getSelectionSnapshot(*explorer)));
}

bool Presenter::copy()
{
  if(m_view->selection().empty())
    return false;
  auto* mime = new QMimeData;
  toMimeData(model(), m_view->selection(), *mime);
  QApplication::clipboard()->setMimeData(mime);
  return true;
}

bool Presenter::cut()
{
  return copy() ? remove() : m_view->hasFocus();
}

bool Presenter::paste()
{
  const auto* mime = QApplication::clipboard()->mimeData();
  return mime
         && (mime->hasFormat(score::mime::timedmessages())
             || mime->hasFormat(score::mime::messagelist()))
         && insert(*mime, snapped(m_cursor));
}

bool Presenter::remove()
{
  // From the lanes, with nothing selected in them: not the process itself
  return submit(removeMessages(model(), m_view->selection())) || m_view->hasFocus();
}

bool Presenter::selectAll()
{
  std::vector<int64_t> all(model().messages().size());
  for(std::size_t i = 0; i < all.size(); i++)
    all[i] = int64_t(i);
  m_view->select(std::move(all));
  return true;
}

bool Presenter::deselectAll()
{
  if(m_view->selection().empty())
    return false;
  m_view->select({});
  return true;
}

void Presenter::fillLaneMenu(QMenu& menu, const Lane& lane, TimeVal date)
{
  const std::vector<int32_t> id{lane.id};
  auto* sub = menu.addMenu(lane.address.toString_unsafe());

  auto* holds = sub->addAction(tr("Holds its value"));
  holds->setCheckable(true);
  holds->setChecked(lane.kind == Kind::State);
  score::setHelp(
      holds, tr("When playback starts in the middle, or when the address is unmuted, the "
                "latest value is sent once. When unchecked, each message only happens at "
                "its date."));
  connect(holds, &QAction::triggered, this, [this, id](bool on) {
    submit(setKind(model(), id, on ? Kind::State : Kind::Event));
  });
  auto* mute = sub->addAction(tr("Mute"));
  mute->setCheckable(true);
  mute->setChecked(lane.muted);
  score::setHelp(mute, tr("Nothing is sent to this address"));
  connect(mute, &QAction::triggered, this, [this, id](bool on) {
    submit(setMuted(model(), id, on));
  });

  auto* thin = sub->addMenu(tr("Thin out"));
  score::setHelp(
      thin->menuAction(),
      tr("Removes the repeated values, and keeps the last value of each period"));
  thin->setEnabled(lane.kind == Kind::State);
  for(const int rate : {60, 30, 10, 1})
    thin->addAction(tr("%1 a second at most").arg(rate), this, [this, id, rate] {
      submit(thinOut(model(), id, rate));
    });
  thin->addAction(
      tr("Only the repeated values"), this, [this, id] { submit(thinOut(model(), id, 0.)); });

  sub->addSeparator();
  sub->addAction(tr("Import values..."), this, [this, addr = lane.address, date] {
    const QPointer self{this};
    const auto file = QFileDialog::getOpenFileName(
        qApp->activeWindow(), tr("Import values"), {}, tr("Values (*.values)"));
    if(self && !file.isEmpty())
      importTake(addr, file, date);
  });
  sub->addAction(tr("Export values..."), this, [this, id] {
    const QPointer self{this};
    const auto file = QFileDialog::getSaveFileName(
        qApp->activeWindow(), tr("Export values"), {}, tr("Values (*.values)"));
    if(!self || file.isEmpty() || !model().lane(id.front()))
      return;
    if(QSaveFile f{file}; f.open(QIODevice::WriteOnly))
    {
      f.write(toValueTake(model(), id.front(), model().duration()));
      f.commit();
    }
  });
  sub->addSeparator();
  sub->addAction(
      tr("Remove address"), this, [this, id] { submit(removeLanes(model(), id)); });
}

void Presenter::fillContextMenu(
    QMenu& menu, QPoint pos, QPointF scenepos, const Process::LayerContextMenuManager& m)
{
  LayerPresenter::fillContextMenu(menu, pos, scenepos, m);
  const QPointF at = m_view->mapFromScene(scenepos);
  const auto date = snapped(m_view->dateAt(at.x()));

  const auto message = m_view->messageAt(at);
  const auto lane = m_view->laneAt(at);
  menu.addAction(
      message ? tr("Edit message...") : tr("Add message..."), this,
      [this, at, pos] { activate(at, pos); });
  auto* snap = menu.addAction(
      tr("Snapshot selected addresses here"), this, [this, date] { snapshot(date); });
  score::setHelp(
      snap, tr("Adds the values that the addresses selected in the device explorer have "
               "now, as for a State"));
  const auto* explorer = Explorer::try_deviceExplorerFromContext(context().context);
  snap->setEnabled(explorer && !explorer->selectedIndexes().empty());
  menu.addSeparator();

  const bool selected = !m_view->selection().empty();
  menu.addAction(tr("Copy messages"), this, [this] { copy(); })->setEnabled(selected);
  const auto* clip = QApplication::clipboard()->mimeData();
  menu.addAction(
          tr("Paste messages"), this,
          [this, date] {
            if(const auto* mime = QApplication::clipboard()->mimeData())
              insert(*mime, date);
          })
      ->setEnabled(clip && canRead(*clip));
  menu.addAction(tr("Remove messages"), this, [this] { remove(); })->setEnabled(selected);
  if(lane)
  {
    menu.addSeparator();
    fillLaneMenu(menu, model().lanes()[*lane], date);
  }
  m.buildExtensions<ContextMenus::MessagesContextMenu>(menu, pos, scenepos, m_context);
}
}
