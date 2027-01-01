#include <score/application/ApplicationContext.hpp>
#include <score/widgets/IntSlider.hpp>
#include <QActionGroup>
#include <Recording/Settings/RecordingSettings.hpp>
#include <Scenario/Document/TimeSync/TimeSyncModel.hpp>
#include <Scenario/Document/Event/EventModel.hpp>
#include <Scenario/Document/State/StateModel.hpp>
#include "RecordMenus.hpp"

#include <Recording/ApplicationPlugin.hpp>
#include <Recording/Record/RecordTools.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Process.hpp>
#include <Scenario/Process/ScenarioModel.hpp>
#include <Scenario/Process/ScenarioPresenter.hpp>
#include <Scenario/Process/ScenarioView.hpp>

#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>

#include <score/document/DocumentContext.hpp>

#include <QPointer>

#include <QHBoxLayout>
#include <QMenu>
#include <QPushButton>
#include <QSpinBox>
#include <QWidgetAction>
#include <algorithm>
#include <memory>
#include <cmath>
#include <score/model/Skin.hpp>
#include <QIcon>
#include <QPainter>
#include <QVBoxLayout>
#include <QToolButton>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QEvent>
#include <score/application/GUIApplicationContext.hpp>
#include <QCoreApplication>
#include <QMainWindow>
#include <QStatusTipEvent>
#include <QEnterEvent>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <score/widgets/ApplicationStyle.hpp>
#include <score/widgets/HelpInteraction.hpp>

namespace Recording
{
namespace
{
//! The icons of the start buttons, drawn in the text colour of the menu
QIcon startIcon(const QString& kind, const QColor& fg)
{
  QPixmap pm{28, 28};
  pm.setDevicePixelRatio(2.);
  pm.fill(Qt::transparent);
  QPainter p{&pm};
  p.setRenderHint(QPainter::Antialiasing, true);
  const QColor red = score::Skin::instance().Tender1.main.brush.color();
  if(kind == QStringLiteral("now"))
  {
    p.setPen(Qt::NoPen);
    p.setBrush(red);
    p.drawEllipse(QRectF{2.5, 2.5, 9., 9.});
  }
  else if(kind == QStringLiteral("beat") || kind == QStringLiteral("bar"))
  {
    p.setPen(QPen{fg, 1.4});
    const int n = kind == QStringLiteral("bar") ? 3 : 1;
    for(int i = 0; i < n; i++)
    {
      const double x = n == 1 ? 7. : 3. + 4. * i;
      p.drawLine(QPointF{x, 2.}, QPointF{x, 12.});
    }
    p.setPen(Qt::NoPen);
    p.setBrush(red);
    p.drawEllipse(QRectF{n == 1 ? 9. : 10., 8.5, 4., 4.});
  }
  else if(kind == QStringLiteral("first"))
  {
    p.setPen(QPen{fg, 1.4});
    p.drawLine(QPointF{9., 2.5}, QPointF{9., 10.});
    p.drawLine(QPointF{9., 2.5}, QPointF{12., 4.});
    p.setPen(Qt::NoPen);
    p.setBrush(fg);
    p.drawEllipse(QRectF{4.5, 8.5, 5., 4.});
  }
  else if(kind == QStringLiteral("play"))
  {
    p.setPen(Qt::NoPen);
    p.setBrush(fg);
    const QPointF tri[3]{{4., 2.5}, {12., 7.}, {4., 11.5}};
    p.drawPolygon(tri, 3);
  }
  return QIcon{pm};
}

//! A choice that is on is drawn in the accent colour, bold; one that does not
//! apply, dimmed. Palettes only: the application has no style sheets.
void paintChoice(QToolButton* b)
{
  QPalette pal = b->parentWidget() ? b->parentWidget()->palette() : b->palette();
  QFont f = b->font();
  f.setBold(b->isCheckable() && b->isChecked());
  QColor dim = pal.color(QPalette::Active, QPalette::WindowText);
  dim.setAlphaF(0.35);
  if(b->isCheckable() && b->isChecked())
  {
    // On the accent's tile that is behind it, over the menu
    const QColor accent = score::accent(pal);
    const QColor tile = score::mix(score::surfaces(pal).popup, accent, 0.24);
    const QColor ink = tile.lightnessF() < 0.5 ? score::readable(accent, tile, 4.5)
                                               : score::inkOn(pal, tile);
    for(auto role : {QPalette::ButtonText, QPalette::WindowText, QPalette::Text})
      pal.setColor(QPalette::Active, role, ink), pal.setColor(QPalette::Inactive, role, ink);
    // What is chosen is read also where it can not be changed
    dim = score::readable(score::mix(ink, tile, 0.35), tile, 4.5);
  }
  for(auto role : {QPalette::ButtonText, QPalette::WindowText, QPalette::Text})
    pal.setColor(QPalette::Disabled, role, dim);
  b->setPalette(pal);
  b->setFont(f);
}

//! A button of the Record menu, highlighted under the mouse as the other
//! entries of a menu are
class ChoiceButton final : public QToolButton
{
public:
  using QToolButton::QToolButton;

protected:
  void enterEvent(QEnterEvent* e) override
  {
    QToolButton::enterEvent(e);
    update();
  }
  void leaveEvent(QEvent* e) override
  {
    QToolButton::leaveEvent(e);
    update();
  }
  void paintEvent(QPaintEvent*) override
  {
    QStylePainter p{this};
    QStyleOptionToolButton opt;
    initStyleOption(&opt);
    if(!(isEnabled() && underMouse()))
    {
      p.drawComplexControl(QStyle::CC_ToolButton, opt);
      return;
    }
    // As a menu's item under the mouse: the highlight and the label, no frame
    p.fillRect(rect(), palette().color(QPalette::Highlight));
    opt.palette.setColor(QPalette::ButtonText, palette().color(QPalette::HighlightedText));
    const int fw = style()->pixelMetric(QStyle::PM_DefaultFrameWidth, &opt, this);
    opt.rect = style()
                   ->subControlRect(QStyle::CC_ToolButton, &opt, QStyle::SC_ToolButton, this)
                   .adjusted(fw, fw, -fw, -fw);
    p.drawControl(QStyle::CE_ToolButtonLabel, opt);
  }
};

//! `tip` is the short text shown over it, `help` what it does, shown in the
//! help of the window; refresh() puts `tip` back once a reason it is greyed
//! out no longer applies
QToolButton* choiceButton(
    QWidget* parent, const QString& text, const QString& tip, const QString& name,
    const QString& help = {})
{
  auto b = new ChoiceButton{parent};
  b->setText(text);
  score::setHelp(b, tip, help.isEmpty() ? tip : help);
  b->setProperty("tip", tip);
  b->setObjectName(name);
  b->setAutoRaise(true);
  b->setFocusPolicy(Qt::TabFocus);
  b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
  QObject::connect(b, &QToolButton::toggled, b, [b] { paintChoice(b); });
  paintChoice(b);
  return b;
}

QHBoxLayout* row(QVBoxLayout* lay)
{
  auto r = new QHBoxLayout;
  r->setContentsMargins(0, 0, 0, 0);
  r->setSpacing(2);
  lay->addLayout(r);
  return r;
}
}

namespace
{
//! Calls `f` when the widget gets the focus: a spin box that selects the
//! number it shows when clicked, changed or not
class OnFocus final : public QObject
{
public:
  OnFocus(QObject* parent, std::function<void()> f)
      : QObject{parent}
      , m_f{std::move(f)}
  {
  }
  bool eventFilter(QObject* o, QEvent* e) override
  {
    if(e->type() == QEvent::FocusIn || e->type() == QEvent::MouseButtonPress)
      m_f();
    return QObject::eventFilter(o, e);
  }

private:
  std::function<void()> m_f;
};

//! Shows what a choice does in the help of the window while the mouse is over
//! it: a menu is a window of its own, which status tips do not leave
class HelpToWindow final : public QObject
{
public:
  using QObject::QObject;
  bool eventFilter(QObject* o, QEvent* e) override
  {
    if(e->type() == QEvent::Enter || e->type() == QEvent::Leave)
      if(auto* win = score::GUIAppContext().mainWindow)
        if(auto* w = qobject_cast<QWidget*>(o))
        {
          QStatusTipEvent tip{e->type() == QEvent::Enter ? w->statusTip() : QString{}};
          QCoreApplication::sendEvent(win, &tip);
        }
    return QObject::eventFilter(o, e);
  }
};
}

void addRecordChoices(
    QMenu& sub, QMenu& root, ApplicationPlugin& plug,
    std::function<void(RecordOptions, int)> record, RecordMenuSources sources,
    std::vector<RecordInto> intos, const QString& section)
{
  auto* set = plug.context.findSettings<Settings::Model>();
  if(!set)
    return;
  auto* pplug = &plug;
  const QPointer<QMenu> proot = &root;

  auto w = new QWidget{&sub};
  w->setObjectName(QStringLiteral("RecordChoices"));
  w->setProperty("section", section);
  auto lay = new QVBoxLayout{w};
  lay->setContentsMargins(6, 4, 6, 4);
  lay->setSpacing(3);
  const QColor fg = w->palette().color(QPalette::WindowText);

  // The new take, or into one of the processes offered: which one, for this
  // menu only
  auto into = std::make_shared<int>(0);
  if(intos.empty())
    intos.push_back({QObject::tr("New"), QObject::tr("A new process")});

  // Start: each button records at once, with the choices below. Every row is
  // in every menu; what cannot apply to what is recorded is greyed out.
  struct Start
  {
    QString kind;
    QString text;
    QString tip;
    RecordOptions::Start start;
    QString grid;
    bool enabled{true};
  };
  const Settings::Starts starts;
  const Settings::Grids grids;
  const std::vector<Start> buttons{
      {QStringLiteral("now"), QObject::tr("Now"), QObject::tr("Record now"),
       RecordOptions::Start::Now, grids.none},
      {QStringLiteral("beat"), QObject::tr("Beat"), QObject::tr("Record from the next beat"),
       RecordOptions::Start::Now, grids.quarter},
      {QStringLiteral("bar"), QObject::tr("Bar"), QObject::tr("Record from the next bar"),
       RecordOptions::Start::Now, grids.bar},
      {QStringLiteral("first"),
       sources.notes ? QObject::tr("First note") : QObject::tr("First value"),
       !sources.events ? QObject::tr("Sound and video send no notes or values to start on")
       : sources.notes ? QObject::tr("Record from the first note that comes")
                       : QObject::tr("Record from the first value that comes"),
       RecordOptions::Start::FirstEvent, grids.none, sources.events},
      {QStringLiteral("play"), QObject::tr("On play"),
       QObject::tr("Record when playback starts"), RecordOptions::Start::OnPlay, grids.none}};

  auto startRow = row(lay);
  for(const auto& b : buttons)
  {
    const QString help
        = b.kind == QStringLiteral("now")
              ? QObject::tr("Starts recording at once, with the choices below. With Count in, "
                            "the count-in's bars are clicked first.")
          : b.kind == QStringLiteral("beat")
              ? QObject::tr("Starts recording on the next beat of the box, in its tempo and "
                            "time signature.")
          : b.kind == QStringLiteral("bar")
              ? QObject::tr("Starts recording on the next bar line of the box, in its tempo "
                            "and time signature.")
          : b.kind == QStringLiteral("first")
              ? QObject::tr("Waits for the first note or value that comes in, and starts "
                            "recording with it: nothing silent before it.")
              : QObject::tr("Starts recording when playback starts, from the start of what "
                            "plays.");
    auto btn = choiceButton(
        w, b.text, b.tip, QStringLiteral("rec-start-") + b.kind,
        b.enabled ? b.tip + QStringLiteral(". ") + help : b.tip);
    btn->setIcon(startIcon(b.kind, fg));
    btn->setEnabled(b.enabled);
    startRow->addWidget(btn);
    QObject::connect(btn, &QToolButton::clicked, &plug, [=] {
      // What the Record button does next time too
      set->setStart(
          b.start == RecordOptions::Start::OnPlay       ? starts.onPlay
          : b.start == RecordOptions::Start::FirstEvent ? starts.firstEvent
                                                        : starts.now);
      set->setStartOn(b.grid);
      auto opt = pplug->defaultOptions();
      // A video is one file, messages are placed as they came, a
      // take into a process changes it: no passes, the length is the take's
      const auto& chosen = intos[std::size_t(*into)];
      const bool newTake = chosen.newTake;
      if((!sources.passes || !newTake || !chosen.loops)
         && opt.passes != RecordOptions::Passes::One)
      {
        opt.lengthBars = opt.passBars;
        opt.passes = RecordOptions::Passes::One;
        opt.passBars = 1.;
      }
      if(!sources.loops || !newTake || !chosen.loops)
        opt.loopFixedLength = false;
      const int which = *into;
      if(proot)
        proot->close();
      record(opt, which);
    });
  }
  startRow->addStretch(1);

  // Toggles: they stay as set, here, in the other menus and for the Record
  // button
  auto togRow = row(lay);
  std::vector<std::pair<QToolButton*, std::function<bool()>>> toggles;
  const auto toggle = [&](const QString& text, const QString& tip, const QString& help,
                          const QString& name, auto getter, auto setter) {
    auto t = choiceButton(w, text, tip, name, help);
    t->setCheckable(true);
    t->setChecked((set->*getter)());
    togRow->addWidget(t);
    QObject::connect(t, &QToolButton::toggled, set, [set, setter, t](bool b) {
      // Only what the viewer changes: a toggle shown as forced does not set
      if(t->isEnabled())
        (set->*setter)(b);
    });
    toggles.push_back({t, [set, getter] { return (set->*getter)(); }});
    return t;
  };
  toggle(
      QObject::tr("Count in"),
      QObject::tr("Click the count-in's bars before recording"),
      QObject::tr("The count-in's bars are clicked on the cue output first, then recording "
                  "starts on the next bar line, the grid chosen, or the first note or value. "
                  "Its length, sound and volume are in the menu of the beat display."),
      QStringLiteral("rec-countin"), &Settings::Model::getCountIn,
      &Settings::Model::setCountIn);
  auto here = toggle(
      QObject::tr("Play from here"),
      QObject::tr("Start playback here to record"),
      QObject::tr("When playback is stopped, it starts from the box, state or point the menu "
                  "was opened on. Off, recording waits until playback reaches it."),
      QStringLiteral("rec-here"), &Settings::Model::getPlayFromHere,
      &Settings::Model::setPlayFromHere);
  toggle(
      QObject::tr("Mute source"),
      QObject::tr("Mute what was recorded once its take is placed"),
      QObject::tr("When the take is placed, the process it was recorded from is muted in "
                  "the same step, so that it is not heard twice. Undo brings both back."),
      QStringLiteral("rec-mute"), &Settings::Model::getMuteSource,
      &Settings::Model::setMuteSource);
  togRow->addStretch(1);

  // Length, in bars, and whether one take of it is placed as a loop
  auto lenRow = row(lay);
  std::vector<QToolButton*> lengthButtons;
  for(int n : {0, 1, 2, 4, 16})
  {
    auto b = choiceButton(
        w, n == 0 ? QStringLiteral("∞") : QString::number(n),
        n == 0 ? QObject::tr("Until stopped")
               : n == 1 ? QObject::tr("1 bar") : QObject::tr("%1 bars").arg(n),
        QStringLiteral("rec-len-%1").arg(n),
        n == 0 ? QObject::tr("The take lasts until recording is stopped.")
               : QObject::tr("The take stops by itself after %n bar(s), counted in the "
                             "box's tempo and time signature. With As a loop it is placed as "
                             "a loop that long; with passes, each pass is that long.",
                             nullptr, n));
    b->setCheckable(true);
    b->setProperty("bars", n);
    lenRow->addWidget(b);
    lengthButtons.push_back(b);
    QObject::connect(b, &QToolButton::clicked, set, [set, n] { set->setLengthBars(n); });
  }
  auto spin = new QSpinBox{w};
  spin->setObjectName(QStringLiteral("rec-len-n"));
  spin->setRange(1, 1024);
  spin->setSuffix(QObject::tr(" bars"));
  score::setHelp(
      spin, QObject::tr("Any number of bars"),
      QObject::tr("The take stops by itself after this many bars. Click it to choose the "
                  "number it shows."));
  {
    const double cur = set->getLengthBars();
    spin->setValue(cur >= 1. ? int(std::lround(cur)) : 8);
  }
  lenRow->addWidget(spin);
  QObject::connect(spin, qOverload<int>(&QSpinBox::valueChanged), set, [set](int n) {
    set->setLengthBars(n);
  });
  // Clicked, it selects the number it shows
  spin->installEventFilter(new OnFocus{spin, [set, spin] { set->setLengthBars(spin->value()); }});
  if(auto* edit = spin->findChild<QLineEdit*>())
    edit->installEventFilter(
        new OnFocus{edit, [set, spin] { set->setLengthBars(spin->value()); }});

  auto asLoop = choiceButton(
      w, QObject::tr("As a loop"),
      QObject::tr("One take of a number of bars is placed as a loop that long"),
      QStringLiteral("rec-asloop"),
      QObject::tr("One take of a number of bars is placed as a loop that long, which "
                  "repeats it for as long as its box lasts. Off, it is placed once. Passes are "
                  "always loops."));
  asLoop->setCheckable(true);
  asLoop->setChecked(set->getLoopFixedLength());
  lenRow->addWidget(asLoop);
  QObject::connect(asLoop, &QToolButton::toggled, set, [set](bool b) {
    set->setLoopFixedLength(b);
  });
  lenRow->addStretch(1);

  // Passes: one take of that length, or pass after pass of it until stopped
  auto passRow = row(lay);
  std::vector<QToolButton*> passButtons;
  {
    const Settings::PassKinds kinds;
    const std::pair<QString, QString> items[]{
        {kinds.one, QObject::tr("One take, stopped after that many bars")},
        {kinds.alternatives,
         QObject::tr("Pass after pass until stopped, every pass in one slot, the last "
                     "playing")},
        {kinds.sideBySide,
         QObject::tr("Pass after pass until stopped, each where it was played")},
        {kinds.last, QObject::tr("Pass after pass until stopped, only the last kept")}};
    for(const auto& [k, tip] : items)
    {
      auto b = choiceButton(
          w, QObject::tr(k.toUtf8().constData()), tip,
          QStringLiteral("rec-pass-") + QString{k}.replace(' ', '-').toLower());
      b->setCheckable(true);
      b->setProperty("kind", k);
      passRow->addWidget(b);
      passButtons.push_back(b);
      QObject::connect(b, &QToolButton::clicked, set, [set, k] { set->setPasses(k); });
    }
  }
  passRow->addStretch(1);

  // Place: where the take was played, or from the start of its box
  auto placeRow = row(lay);
  std::vector<QToolButton*> placeButtons;
  {
    const Settings::Placements places;
    const std::pair<QString, QString> items[]{
        {places.wherePlayed,
         QObject::tr("The take starts in its box at the date it was played. Placed while "
                     "playing, it is heard when playback comes back there")},
        {places.atStart,
         QObject::tr("The take starts with its box; a loop plays in time from there")}};
    for(const auto& [k, tip] : items)
    {
      auto b = choiceButton(
          w, QObject::tr(k.toUtf8().constData()), tip,
          QStringLiteral("rec-place-") + QString{k}.replace(' ', '-').toLower());
      b->setCheckable(true);
      b->setProperty("kind", k);
      placeRow->addWidget(b);
      placeButtons.push_back(b);
      QObject::connect(b, &QToolButton::clicked, set, [set, k] { set->setPlacement(k); });
    }
  }
  placeRow->addStretch(1);

  // Into: a new take, or a process of the box
  auto intoRow = row(lay);
  std::vector<QToolButton*> intoButtons;
  const bool intoChoice = intos.size() > 1;
  for(std::size_t i = 0; i < intos.size(); i++)
  {
    auto b = choiceButton(
        w, intos[i].label, intos[i].tip, QStringLiteral("rec-into-%1").arg(i),
        intos[i].tip + QStringLiteral(". ")
            + (intos[i].newTake ? QObject::tr("The take is placed as a new process.")
                                : QObject::tr("The take changes this process: it is "
                                              "neither a loop nor in passes.")));
    b->setCheckable(true);
    b->setEnabled(intoChoice);
    intoRow->addWidget(b);
    intoButtons.push_back(b);
  }
  intoRow->addStretch(1);

  // Keeps the buttons in step with the settings, which the other menus and
  // the settings page change too
  const auto refresh = [=] {
    const double cur = set->getLengthBars();
    bool preset = false;
    for(auto* b : lengthButtons)
    {
      const bool on = std::abs(cur - b->property("bars").toInt()) < 1e-9;
      b->setChecked(on);
      preset = preset || on;
    }
    {
      QFont f = spin->font();
      f.setBold(!preset && cur >= 1.);
      spin->setFont(f);
      if(!preset && cur >= 1.)
      {
        const QSignalBlocker block{spin};
        spin->setValue(int(std::lround(cur)));
      }
    }
    const bool bars = cur > 0.;
    const Settings::PassKinds kinds;
    QString pk = set->getPasses();
    if(!QStringList(kinds).contains(pk))
      pk = kinds.one;
    // What the take goes into: a process it changes is neither a loop nor
    // in passes
    const auto& chosen = intos[std::size_t(*into)];
    const bool newTake = chosen.newTake;

    // Passes: with a length, for a new take, of what makes several
    const bool canPass = sources.passes && newTake && chosen.loops;
    const bool passes = bars && canPass;
    const QString noPasses
        = !sources.passes ? QObject::tr("One take: a video is one file")
          : !newTake      ? QObject::tr("One take: recorded into %1").arg(chosen.label)
          : !chosen.loops
              ? QObject::tr("One take: %1 are placed as they were recorded").arg(chosen.label)
          : !bars ? QObject::tr("Choose a number of bars first")
                  : QString{};
    const bool onePass = !canPass || pk == kinds.one;
    for(auto* b : passButtons)
    {
      b->setEnabled(passes);
      b->setChecked(b->property("kind").toString() == (canPass ? pk : kinds.one));
      b->setToolTip(noPasses.isEmpty() ? b->property("tip").toString() : noPasses);
    }

    // One take as a loop: with a length, for a new take placed as a loop
    asLoop->setEnabled(bars && sources.loops && newTake && chosen.loops && onePass);
    asLoop->setChecked(set->getLoopFixedLength());
    asLoop->setToolTip(
        !sources.loops ? QObject::tr("Placed as long as it was recorded: a video")
        : !newTake ? QObject::tr("Recorded into %1, which is not placed again").arg(chosen.label)
        : !chosen.loops
            ? QObject::tr("%1 are placed as long as they were recorded").arg(chosen.label)
        : !bars    ? QObject::tr("Choose a number of bars first")
        : !onePass ? QObject::tr("Passes are always placed as loops")
                   : asLoop->property("tip").toString());

    // Place: for a new take in a box that is there, unless each pass is where
    // it was played
    {
      const Settings::Placements places;
      QString pl = set->getPlacement();
      if(!QStringList(places).contains(pl))
        pl = places.wherePlayed;
      const bool sideBySide = passes && pk == kinds.sideBySide;
      const QString noPlace
          = !newTake ? QObject::tr("Recorded into %1, which is not placed again").arg(chosen.label)
            : sources.ownBox
                ? QObject::tr("In a new box made where it was played: it starts with it")
            : sideBySide ? QObject::tr("Side by side: each pass is where it was played")
                         : QString{};
      for(auto* b : placeButtons)
      {
        b->setEnabled(noPlace.isEmpty());
        b->setChecked(b->property("kind").toString() == pl);
        b->setToolTip(noPlace.isEmpty() ? b->property("tip").toString() : noPlace);
      }
    }

    for(auto& [t, get] : toggles)
      t->setChecked(get());
    // Opened at a date, a stopped playback always starts there
    if(sources.playsHere)
    {
      here->setEnabled(false);
      here->setChecked(true);
      here->setToolTip(QObject::tr("Playback starts where the menu was opened"));
    }
    for(std::size_t i = 0; i < intoButtons.size(); i++)
      intoButtons[i]->setChecked(int(i) == *into);
  };
  for(std::size_t i = 0; i < intoButtons.size(); i++)
    QObject::connect(intoButtons[i], &QToolButton::clicked, w, [into, i, refresh] {
      *into = int(i);
      refresh();
    });
  QObject::connect(set, &Settings::Model::LengthBarsChanged, w, refresh);
  QObject::connect(set, &Settings::Model::PassesChanged, w, refresh);
  QObject::connect(set, &Settings::Model::PlacementChanged, w, refresh);
  QObject::connect(set, &Settings::Model::LoopFixedLengthChanged, w, refresh);
  QObject::connect(set, &Settings::Model::CountInChanged, w, refresh);
  QObject::connect(set, &Settings::Model::PlayFromHereChanged, w, refresh);
  QObject::connect(set, &Settings::Model::MuteSourceChanged, w, refresh);
  refresh();

  auto help = new HelpToWindow{w};
  for(auto* c : w->findChildren<QWidget*>())
    if(!c->statusTip().isEmpty())
      c->installEventFilter(help);

  auto wa = new QWidgetAction{&sub};
  wa->setDefaultWidget(w);
  sub.addAction(wa);
}

namespace
{
using AddressRecorder = std::function<void(AddressPlacement, RecordOptions)>;

//! The timing entries for addresses, values as automations (MIDI devices as
//! notes, sound and video inputs as files), and the same with values as messages
void addAddressTiming(
    QMenu& sub, QMenu& root, ApplicationPlugin& plug, AddressKinds kinds,
    AddressRecorder rec, const QString& section = {}, bool playsHere = false,
    bool ownBox = false)
{
  // Sounds, notes and the automations of numbers are placed as ports'
  // takes, in passes or loops; messages as long as they were recorded
  const RecordMenuSources sources{
      .events = kinds.values || kinds.midi,
      .notes = kinds.midi && !kinds.values,
      .playsHere = playsHere,
      .ownBox = ownBox};
  std::vector<RecordInto> intos;
  if(kinds.values)
    intos = {
        {QObject::tr("Automations"), QObject::tr("A curve per number that moves")},
        {QObject::tr("Messages"),
         QObject::tr("Every value at its date, in one process"), true,
         kinds.midi || kinds.streams}};
  addRecordChoices(
      sub, root, plug,
      [rec](RecordOptions opt, int into) {
    rec(into == 1 ? AddressPlacement::Messages : AddressPlacement::Automations, opt);
  },
      sources, std::move(intos), section);
}

AddressKinds kindsOf(
    const score::DocumentContext& ctx, const std::vector<State::Address>& addresses)
{
  if(auto* devices = ctx.findPlugin<Explorer::DeviceDocumentPlugin>())
    return addressKinds(*devices, addresses);
  return {};
}
}

void addAddressEntries(
    QMenu& sub, QMenu& root, ApplicationPlugin& plug, Scenario::IntervalModel& box,
    std::vector<State::Address> addresses, std::optional<QPointF> pos,
    const score::DocumentContext& ctx)
{
  const QPointer<Scenario::IntervalModel> target = &box;
  auto* pplug = &plug;
  addAddressTiming(
      sub, root, plug, kindsOf(ctx, addresses),
      [=](AddressPlacement placement, RecordOptions opt) {
    if(target)
      pplug->recordAddressesInto(*target, addresses, placement, pos, opt);
  });
}

void addCountInEntries(QMenu& menu, const score::ApplicationContext& ctx)
{
  auto* set = ctx.findSettings<Settings::Model>();
  if(!set)
    return;
  {
    auto act = menu.addAction(QObject::tr("Metronome"));
    act->setCheckable(true);
    act->setChecked(set->getMetronome());
    score::setHelp(
        act, QObject::tr("Metronome"),
        QObject::tr("Metronome\nClick the beats on the cue output while playing."));
    QObject::connect(act, &QAction::toggled, set, [set](bool b) { set->setMetronome(b); });
  }
  {
    auto act = menu.addAction(QObject::tr("Count in before playback"));
    act->setCheckable(true);
    act->setChecked(set->getCountInOnPlay());
    score::setHelp(
        act, QObject::tr("Count in before playback"),
        QObject::tr("Count in before playback\nPlay waits for the count-in's bars of "
                    "clicks."));
    QObject::connect(
        act, &QAction::toggled, set, [set](bool b) { set->setCountInOnPlay(b); });
  }
  // The length of the count-in
  {
    auto sub = menu.addMenu(QObject::tr("Count-in length"));
    score::setHelp(
        sub->menuAction(), QObject::tr("Count-in length"),
        QObject::tr("Count-in length\nHow many bars of clicks the count-in lasts."));
    auto group = new QActionGroup{sub};
    for(int n : {1, 2, 4})
    {
      auto act = sub->addAction(
          n == 1 ? QObject::tr("1 bar") : QObject::tr("%1 bars").arg(n));
      act->setCheckable(true);
      act->setChecked(set->getCountInBars() == n);
      group->addAction(act);
      QObject::connect(act, &QAction::triggered, set, [set, n] { set->setCountInBars(n); });
    }
  }
  menu.addSeparator();

  // How both click, on the cue output: their sound, volume and accent
  {
    auto sounds = menu.addMenu(QObject::tr("Sound"));
    score::setHelp(
        sounds->menuAction(), QObject::tr("Sound"),
        QObject::tr("Sound\nWhat the metronome and the count-in click with."));
    auto group = new QActionGroup{sounds};
    const QStringList names = Settings::ClickSounds{};
    for(const QString& name : names)
    {
      auto act = sounds->addAction(QObject::tr(name.toUtf8().constData()));
      act->setCheckable(true);
      act->setChecked(set->getClickSound() == name);
      group->addAction(act);
      QObject::connect(act, &QAction::triggered, set, [set, name] { set->setClickSound(name); });
    }
  }
  {
    // score's slider, its name and value written in it, as the volume of the
    // transport
    struct ClickVolume final : score::IntSlider
    {
      using IntSlider::IntSlider;
      void paintEvent(QPaintEvent*) override
      {
        paintWithText(QObject::tr("Volume: %1 %").arg(value()));
      }
    };
    auto w = new QWidget{&menu};
    auto lay = new QHBoxLayout{w};
    lay->setContentsMargins(6, 3, 6, 3);
    auto slider = new ClickVolume{Qt::Horizontal, w};
    slider->setRange(0, 100, 100);
    slider->setValue(set->getClickVolume());
    slider->setMinimumWidth(140);
    score::setHelp(
        slider, QObject::tr("Volume"),
        QObject::tr("Volume\nHow loud the metronome and the count-in click, on the cue "
                    "output."));
    lay->addWidget(slider);
    QObject::connect(
        slider, &score::IntSlider::valueChanged, set, [set](int v) { set->setClickVolume(v); });
    auto wa = new QWidgetAction{&menu};
    wa->setDefaultWidget(w);
    menu.addAction(wa);
  }
  {
    auto act = menu.addAction(QObject::tr("Accent the first beat"));
    score::setHelp(
        act, QObject::tr("Accent the first beat"),
        QObject::tr("Accent the first beat\nThe first beat of each bar clicks with the accent sound."));
    act->setCheckable(true);
    act->setChecked(set->getClickAccent());
    QObject::connect(act, &QAction::toggled, set, [set](bool b) { set->setClickAccent(b); });
  }

}

RecordMenuTarget targetAt(const Scenario::ScenarioPresenter& pres, QPointF scenePoint)
{
  RecordMenuTarget target;
  target.scenario = const_cast<Scenario::ProcessModel*>(&pres.model());
  target.point = pres.toScenarioPoint(pres.view().mapFromScene(scenePoint));
  target.point.date = std::max(target.point.date, TimeVal::zero());
  target.point.y = std::clamp(target.point.y, 0., 1.);
  target.dated = true;
  target.after = Scenario::startStateAt(pres, scenePoint);
  if(!target.after)
    target.box = const_cast<Scenario::IntervalModel*>(Scenario::boxAt(pres, scenePoint));
  return target;
}

void addRecordEntries(
    QMenu& menu, ApplicationPlugin& plug, const score::DocumentContext& ctx,
    RecordMenuTarget target)
{
  auto* pplug = &plug;
  if(plug.recording(ctx))
  {
    auto stop = menu.addAction(QObject::tr("Stop recording"));
    QObject::connect(stop, &QAction::triggered, &plug, [pplug] { pplug->stopSession(); });
    return;
  }

  auto sub = menu.addMenu(QObject::tr("Record"));
  sub->setToolTipsVisible(true);
  // One recording at a time, in the whole application
  if(plug.session())
  {
    sub->addAction(QObject::tr("Recording in another document"))->setEnabled(false);
    return;
  }

  // In the time of what the takes go in
  const bool dated = target.dated;
  const TimeVal date
      = !target.box || target.host ? target.point.date
        : dated ? std::max(TimeVal::zero(), target.point.date - target.box->date())
                : TimeVal::zero();

  // What is recorded is named on a line of its own, its choices under it:
  // the processes selected, else those armed (what the Record button
  // records), then the addresses selected in the explorer
  const auto heading = [&](const QString& what, QStringList names, const QString& tip) {
    names.removeDuplicates();
    QString text = what;
    if(!names.isEmpty())
    {
      constexpr int shown = 3;
      QString list = QStringList(names.mid(0, shown)).join(QStringLiteral(", "));
      if(names.size() > shown)
        list = QObject::tr("%1 and %2 more").arg(list).arg(names.size() - shown);
      text = QObject::tr("%1: %2").arg(what, list);
    }
    auto act = sub->addAction(text);
    act->setEnabled(false);
    act->setToolTip(tip);
  };
  const QString where
      = target.host    ? QObject::tr("Recorded into %1, where it is played")
                          .arg(target.host->prettyName())
        : target.box   ? QObject::tr("Recorded into this box")
        : target.after ? QObject::tr("Recorded into a new box after this state")
                       : QObject::tr("Recorded into a new box where the menu was opened");
  {
    bool armed{};
    const auto ports = plug.portsToRecord(
        ctx, &armed, target.host, target.selection ? &*target.selection : nullptr);
    if(ports.empty())
    {
      sub->addAction(QObject::tr("Select or arm processes to record them"))
          ->setEnabled(false);
    }
    else
    {
      bool midi = false;
      QStringList names;
      for(auto* p : ports)
      {
        midi = midi || p->type() == Process::PortType::Midi;
        if(auto* proc = Process::parentProcess(p))
          names.push_back(proc->prettyName());
      }
      heading(
          armed ? QObject::tr("The armed processes") : QObject::tr("The selected processes"),
          names, where);
      const auto pos = target.nodePosition;
      const auto* pctx = &ctx;
      const QPointer<const Scenario::IntervalModel> into = target.box;
      const QPointer<const Scenario::StateModel> after = target.after;
      // The background of a scenario: a new box there, as for addresses
      const QPointer<const Scenario::ProcessModel> in
          = !target.box && !target.after ? target.scenario : nullptr;
      const QPointer<const Process::ProcessModel> host = target.host;
      const double y = target.point.y;
      const auto selection = target.selection;
      addRecordChoices(
          *sub, menu, plug,
          [=](RecordOptions opt, int) {
        if(host)
          opt.takesHost = host;
        else
          opt.takesInto = into;
        opt.takesAfter = after;
        opt.takesIn = in;
        opt.takesY = y;
        opt.takesDate = date;
        opt.playFromHere |= dated;
        pplug->recordSelection(*pctx, pos, opt, selection ? &*selection : nullptr);
      },
          {.events = midi,
           .notes = true,
           .playsHere = dated,
           .ownBox = !target.box || target.host},
          {},
          QStringLiteral("processes"));
    }
  }
  sub->addSeparator();
  {
    const auto addresses = plug.selectedAddresses(ctx);
    if(addresses.empty())
    {
      sub->addAction(QObject::tr("Select devices or addresses in the explorer to record them"))
          ->setEnabled(false);
    }
    else
    {
      QStringList names;
      for(const auto& a : addresses)
        names.push_back(a.toString());
      heading(QObject::tr("The selected addresses"), names, where);
      const QPointer<Scenario::IntervalModel> box = target.box;
      const QPointer<const Scenario::StateModel> after = target.after;
      const QPointer<const Process::ProcessModel> host = target.host;
      const bool hasHost = target.host != nullptr;
      const bool hasAfter = target.after != nullptr;
      const QPointer<Scenario::ProcessModel> scenario = target.scenario;
      const auto pt = target.point;
      const auto pos = target.nodePosition;
      addAddressTiming(
          *sub, menu, plug, kindsOf(ctx, addresses),
          [=](AddressPlacement placement, RecordOptions opt) {
        if(hasHost && !host)
          return;
        opt.takesHost = host;
        opt.takesDate = date;
        opt.playFromHere |= dated;
        if(!host)
          opt.takesInto = box;
        if(box)
          pplug->recordAddressesInto(*box, addresses, placement, pos, opt);
        else if(scenario && (!hasAfter || after))
          pplug->recordAddresses(*scenario, pt, addresses, placement, opt, after.data());
      }, QStringLiteral("addresses"), dated, !target.box || target.host);
    }
  }

  // What the armed processes just played
  if(plug.captureSession())
  {
    sub->addSeparator();
    auto cap = sub->addAction(QObject::tr("Capture the last bars played"));
    QObject::connect(cap, &QAction::triggered, &plug, [pplug] { pplug->capture(); });
  }
}
}
