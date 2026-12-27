#include "PatternEditor.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Style/Pixmaps.hpp>
#include <Process/ProcessFactory.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/model/Skin.hpp>
#include <score/tools/Bind.hpp>
#include <score/widgets/ApplicationStyle.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/detail/math.hpp>

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QFormLayout>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QLineEdit>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <Patternist/PatternController.hpp>
#include <Patternist/PatternEdit.hpp>
#include <Patternist/PatternModel.hpp>
#include <Patternist/PatternTimeGrid.hpp>
#include <Patternist/PatternView.hpp>

namespace Patternist
{
namespace
{
//! A tool button that lights up under the mouse and while pressed or
//! checked, in the skin's colours. Drawn by hand rather than with a style
//! sheet: the deployment builds of Qt are configured with
//! QT_NO_STYLE_STYLESHEET, where setStyleSheet is not declared at all.
class Button final : public QToolButton
{
public:
  //! `filled` draws its background at rest too, as the pattern bank does.
  Button(const QString& text, const QString& tip, bool filled, QWidget* parent)
      : QToolButton{parent}
      , m_filled{filled}
  {
    setText(text);
    setToolTip(tip);
    setAutoRaise(true);
    setAttribute(Qt::WA_Hover);
  }

  QSize sizeHint() const override
  {
    const QFontMetrics fm{font()};
    return {fm.horizontalAdvance(text()) + 14 + menuWidth(), fm.height() + 8};
  }

private:
  //! The part that opens the menu, when the button has one besides its click.
  int menuWidth() const
  {
    return popupMode() == QToolButton::MenuButtonPopup && menu() ? 14 : 0;
  }

  void paintEvent(QPaintEvent*) override
  {
    auto& skin = score::Skin::instance();
    const bool on = isDown() || isChecked();
    const bool hovered = underMouse() && isEnabled();
    QPainter p{this};
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(hovered ? QPen{skin.Gray.main.brush.color(), 1.} : QPen{Qt::NoPen});
    p.setBrush(
        on        ? skin.Base4.main.brush.color()
        : hovered ? skin.Emphasis2.main.brush.color()
        : m_filled ? skin.Background2.main.brush.color()
                   : QColor{Qt::transparent});
    p.drawRoundedRect(QRectF{rect()}.adjusted(0.5, 0.5, -0.5, -0.5), 2., 2.);
    p.setPen(
        !isEnabled() ? skin.Gray.main.brush.color()
        : on         ? skin.Dark.main.brush.color()
                     : skin.Light.main.brush.color());
    p.setFont(font());
    const int mw = menuWidth();
    p.drawText(rect().adjusted(0, 0, -mw, 0), Qt::AlignCenter, text());
    if(mw > 0)
    {
      const QPointF c{width() - mw / 2. - 1., height() / 2. + 1.};
      p.setPen(Qt::NoPen);
      p.setBrush(isEnabled() ? skin.Light.main.brush.color() : skin.Gray.main.brush.color());
      p.drawPolygon(QPolygonF{
          {QPointF{c.x() - 3.5, c.y() - 2.}, QPointF{c.x() + 3.5, c.y() - 2.},
           QPointF{c.x(), c.y() + 2.}}});
      p.setPen(QPen{skin.Gray.main.brush.color(), 1.});
      p.drawLine(QPointF{width() - mw - 0.5, 5.}, QPointF{width() - mw - 0.5, height() - 5.});
    }
  }

  bool m_filled{};
};
}

static QToolButton* toolButton(const QString& text, const QString& tip, QWidget* parent)
{
  return new Button{text, tip, false, parent};
}

Editor::Editor(
    ProcessModel& model, const score::DocumentContext& ctx, QWidget* parent,
    View* grid)
    : QWidget{parent}
    , m_model{&model}
    , m_controller{new Controller{model, ctx, this}}
{
  if(!grid)
  {
    setWindowTitle(model.metadata().getName());
    setAttribute(Qt::WA_DeleteOnClose);
    resize(960, 600);

    model.externalUI = this;
    model.externalUIVisible(true);
  }

  auto lay = new QVBoxLayout{this};
  lay->setContentsMargins(4, 4, 4, 4);
  lay->setSpacing(2);

  // Pattern bank
  {
    auto row = new QHBoxLayout;
    row->setSpacing(2);
    row->addWidget(new QLabel{tr("Patterns"), this});

    auto area = new QScrollArea{this};
    area->setFrameShape(QFrame::NoFrame);
    area->setWidgetResizable(true);
    area->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto bank = new QWidget{area};
    m_bank = new QHBoxLayout{bank};
    m_bank->setContentsMargins(0, 0, 0, 0);
    m_bank->setSpacing(1);
    m_bank->addStretch(1);
    area->setWidget(bank);
    area->setFixedHeight(28);
    row->addWidget(area, 1);

    // How the lanes are laid out, by the pattern controls.
    auto layout = new QButtonGroup{this};
    for(bool rings : {false, true})
    {
      auto b = new Button{
          rings ? tr("Rings") : tr("Grid"),
          rings ? tr("The lanes as concentric rings, each its own loop")
                : tr("The lanes as rows, lined up in time"),
          true, this};
      b->setCheckable(true);
      b->setChecked(!rings);
      layout->addButton(b);
      connect(b, &QToolButton::clicked, this, [this, rings] { setRings(rings); });
      row->addWidget(b);
    }
    row->addSpacing(12);

    auto dup = toolButton(QStringLiteral("+"), tr("Duplicate the pattern"), this);
    connect(
        dup, &QToolButton::clicked, this, [this] { m_controller->duplicatePattern(); });
    row->addWidget(dup);
    m_removePattern = toolButton(QStringLiteral("-"), tr("Remove the pattern"), this);
    connect(m_removePattern, &QToolButton::clicked, this, [this] {
      m_controller->removePattern();
    });
    row->addWidget(m_removePattern);
    lay->addLayout(row);
  }

  // Pattern tools
  {
    auto row = new QHBoxLayout;
    row->setSpacing(2);
    const auto add = [&](const QString& text, const QString& tip, auto f) {
      auto b = toolButton(text, tip, this);
      connect(b, &QToolButton::clicked, this, f);
      row->addWidget(b);
      return b;
    };
    m_select = add(
        tr("Select"),
        tr("Drag over steps to select them, or hold Ctrl\n"
           "Ctrl-click a lane header, or All lanes: pick whole lanes\n"
           "Ctrl+C, Ctrl+X: copy, cut\n"
           "Ctrl+V: paste on the step under the mouse\n"
           "Delete: clear\n"
           "Escape: deselect"),
        [this](bool on) { m_view->setSelectMode(on); });
    m_select->setCheckable(true);
    row->addSpacing(12);
    add(tr("Copy"),
        tr("Copy the selected steps, or the lanes picked with Ctrl-click or All lanes"),
        [this] { copy(); });
    m_paste = add(
        tr("Paste"),
        tr("Paste copied steps on the step under the mouse, copied lanes over the "
           "lanes picked or from the lane under the mouse, or a copied pattern over "
           "this one"),
        [this] { paste(); });
    const auto updatePaste = [this] {
      auto md = QApplication::clipboard()->mimeData();
      m_paste->setEnabled(
          md && (patternFromMime(*md) || stepsFromMime(*md) || lanesFromMime(*md)));
    };
    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, updatePaste);
    updatePaste();
    add(tr("Clear"), tr("Clear the selected steps, or the lanes picked"),
        [this] { clear(); });
    add(QStringLiteral("◀"), tr("Rotate the pattern one step left"),
        [this] { m_controller->rotate(-1); });
    add(QStringLiteral("▶"), tr("Rotate the pattern one step right"),
        [this] { m_controller->rotate(1); });
    add(tr("Random"), tr("Fill the pattern at random"),
        [this] { m_controller->randomize(); });
    row->addSpacing(12);

    row->addWidget(new QLabel{tr("Transpose"), this});
    const std::pair<int, QString> moves[]
        = {{-12, tr("Every lane's note an octave down")},
           {-1, tr("Every lane's note a semitone down")},
           {1, tr("Every lane's note a semitone up")},
           {12, tr("Every lane's note an octave up")}};
    for(const auto& [semitones, tip] : moves)
      add(semitones > 0 ? QStringLiteral("+%1").arg(semitones) : QString::number(semitones),
          tip, [this, semitones = semitones] { m_controller->transpose(semitones); });
    row->addSpacing(12);

    row->addWidget(new QLabel{tr("Steps"), this});
    m_steps = new QSpinBox{this};
    m_steps->setRange(1, Pattern::maxLength);
    m_steps->setKeyboardTracking(false);
    connect(m_steps, &QSpinBox::valueChanged, this, [this](int v) {
      m_controller->setLength(v);
    });
    row->addWidget(m_steps);

    row->addWidget(new QLabel{tr("Rate"), this});
    m_rate = new QSpinBox{this};
    m_rate->setRange(1, 64);
    m_rate->setPrefix(QStringLiteral("1/"));
    m_rate->setToolTip(tr("Steps per whole note"));
    m_rate->setKeyboardTracking(false);
    connect(m_rate, &QSpinBox::valueChanged, this, [this](int v) {
      m_controller->setDivision(v);
    });
    row->addWidget(m_rate);
    row->addSpacing(12);

    {
      auto b = add(
          tr("Add lane"), tr("Add an empty lane under the selected one"),
          [this] { m_controller->addLane(m_view->selectedLane()); });
      // The accent and slide lanes from its menu.
      auto menu = new QMenu{b};
      m_addAccent = menu->addAction(tr("Accent lane"), this, [this] {
        m_controller->addControlLane(accentLane);
      });
      m_addAccent->setToolTip(tr("Raises the velocity of the notes on its steps"));
      m_addSlide = menu->addAction(tr("Slide lane"), this, [this] {
        m_controller->addControlLane(slideLane);
      });
      m_addSlide->setToolTip(tr("Holds the notes on its steps into the next ones"));
      menu->setToolTipsVisible(true);
      b->setMenu(menu);
      b->setPopupMode(QToolButton::MenuButtonPopup);
    }
    add(QStringLiteral("▲"), tr("Move the selected lane up (Alt+Up)"),
        [this] { m_controller->moveLane(m_view->selectedLane(), -1); });
    add(QStringLiteral("▼"), tr("Move the selected lane down (Alt+Down)"),
        [this] { m_controller->moveLane(m_view->selectedLane(), 1); });
    row->addStretch(1);

    m_status = new QLabel{this};
    m_status->setEnabled(false);
    row->addWidget(m_status);
    auto clearStatus = new QTimer{this};
    clearStatus->setSingleShot(true);
    connect(clearStatus, &QTimer::timeout, m_status, &QLabel::clear);
    m_controller->status = [this, clearStatus](const QString& text) {
      m_status->setText(text);
      clearStatus->start(2500);
    };
    lay->addLayout(row);
  }

  // The full view's grid: its presenter turns its edits into commands and
  // gives it the main view's menu.
  if(grid)
  {
    m_view = grid;
    connect(m_view, &View::fieldRandomized, this, [this](int lane, int f) {
      m_controller->randomizeField(StepField(f), lane);
    });
    connect(m_view, &View::fieldReset, this, [this](int lane, int f) {
      m_controller->resetField(StepField(f), lane);
    });
    connect(m_view, &View::laneSelected, this, [this] { updateLanePanel(); });
    connect(
        m_view, &View::stepMenuRequested, this,
        [this](int lane, int step, QPoint screen) { showStepMenu(lane, step, screen); });
    m_lanePanel = makeLanePanel();
  }
  // Grid
  else
  {
    auto& skin = score::Skin::instance();
    m_scene = new QGraphicsScene{this};
    m_graphics = new QGraphicsView{m_scene, this};
    m_graphics->setFrameShape(QFrame::NoFrame);
    m_graphics->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // Many lanes in a small window scroll, rather than get too low to use.
    m_graphics->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_graphics->viewport()->installEventFilter(this);
    m_graphics->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    m_graphics->setBackgroundBrush(skin.Background1.main.brush);
    m_graphics->setRenderHint(QPainter::Antialiasing, false);
    m_graphics->setMouseTracking(true);

    m_view = new View{model, nullptr};
    m_view->setMode(View::Mode::Fit);
    m_view->setAdvanced(true);
    auto grid = new TimeGridWatcher{model, this};
    connect(grid, &TimeGridWatcher::changed, m_view, &View::setTimeGrid);
    m_view->setTimeGrid(grid->grid());
    m_scene->addItem(m_view);
    m_controller->attach(*m_view);
    connect(m_view, &View::askContextMenu, this, [this](QPoint screen, QPointF scene) {
      QMenu menu;
      m_controller->fillMenu(
          menu, m_view->headerLaneAt(m_view->mapFromScene(scene)), m_view->selectedLane());
      menu.exec(screen);
    });
    connect(m_view, &View::dropReceived, this, [this](const QPointF&, const QMimeData& md) {
      m_controller->drop(md);
    });
    connect(m_view, &View::fieldRandomized, this, [this](int lane, int f) {
      m_controller->randomizeField(StepField(f), lane);
    });
    connect(m_view, &View::fieldReset, this, [this](int lane, int f) {
      m_controller->resetField(StepField(f), lane);
    });
    connect(m_view, &View::laneSelected, this, [this] { updateLanePanel(); });
    connect(
        m_view, &View::stepMenuRequested, this,
        [this](int lane, int step, QPoint screen) { showStepMenu(lane, step, screen); });

    auto body = new QHBoxLayout;
    body->setSpacing(4);
    body->addWidget(m_graphics, 1);
    body->addWidget(m_lanePanel = makeLanePanel());
    lay->addLayout(body, 1);
  }

  con(model, &ProcessModel::patternsChanged, this, [this] {
    updateBank();
    updatePatternControls();
    updateLanePanel();
    fitGrid();
  });
  con(model, &ProcessModel::currentPatternChanged, this, [this] {
    updateBank();
    updatePatternControls();
    updateLanePanel();
    fitGrid();
  });
  con(model, &ProcessModel::execPattern, this, [this](int cur, int next) {
    if(cur != m_playing || next != m_pending)
    {
      m_playing = cur;
      m_pending = next;
      updateBank();
    }
  });
  con(model.metadata(), &score::ModelMetadata::NameChanged, this,
      [this](const QString& name) { setWindowTitle(name); });

  // Another skin: what is drawn from its colours is drawn again.
  connect(&score::Skin::instance(), &score::Skin::changed, this, [this] {
    if(m_graphics)
      m_graphics->setBackgroundBrush(score::Skin::instance().Background1.main.brush);
    for(auto b : findChildren<QToolButton*>())
      b->update();
  });

  m_controller->selectLanesIn(*m_view);
  addShortcuts();
  updateBank();
  updatePatternControls();
  updateLanePanel();
  QTimer::singleShot(0, this, [this] { fitGrid(); });
}

QWidget* Editor::makeLanePanel()
{
  auto panel = new QGroupBox{tr("Lane"), this};
  panel->setFixedWidth(190);
  auto form = m_laneForm = new QFormLayout{panel};
  form->setContentsMargins(4, 4, 4, 4);

  const auto lane = [this] { return m_view->selectedLane(); };

  m_laneLength = new QSpinBox{panel};
  m_laneLength->setRange(0, Pattern::maxLength);
  m_laneLength->setSpecialValueText(tr("Pattern"));
  m_laneLength->setToolTip(tr("Steps before the lane loops"));
  m_laneLength->setKeyboardTracking(false);
  connect(m_laneLength, &QSpinBox::valueChanged, this, [this, lane](int v) {
    m_controller->editLane(lane(), [v](Lane& l) { l.length = v; });
  });
  form->addRow(tr("Steps"), m_laneLength);

  m_laneDivision = new QSpinBox{panel};
  m_laneDivision->setRange(0, 64);
  m_laneDivision->setSpecialValueText(tr("Pattern"));
  m_laneDivision->setPrefix(QStringLiteral("1/"));
  m_laneDivision->setToolTip(tr("Steps per whole note"));
  m_laneDivision->setKeyboardTracking(false);
  connect(m_laneDivision, &QSpinBox::valueChanged, this, [this, lane](int v) {
    m_controller->editLane(lane(), [v](Lane& l) { l.division = v; });
  });
  form->addRow(tr("Rate"), m_laneDivision);

  m_laneVelocity = new QSpinBox{panel};
  m_laneVelocity->setRange(0, 127);
  m_laneVelocity->setKeyboardTracking(false);
  connect(m_laneVelocity, &QSpinBox::valueChanged, this, [this, lane](int v) {
    m_controller->editLane(lane(), [v](Lane& l) { l.velocity = v / 127.f; });
  });
  form->addRow(tr("Velocity"), m_laneVelocity);

  // Which spreads each hit of a ratchet draws for itself.
  auto perHitLabel = new QLabel{tr("Random on each hit"), panel};
  perHitLabel->setToolTip(
      tr("Checked: each hit of a ratchet gets its own random value\n"
         "Unchecked: the whole note shares one"));
  form->addRow(perHitLabel);
  auto perHit = new QWidget{panel};
  auto perHitRow = new QVBoxLayout{perHit};
  perHitRow->setContentsMargins(0, 0, 0, 0);
  const std::pair<uint8_t, QString> spreads[]
      = {{Lane::VelocityPerHit, tr("Velocity")},
         {Lane::PitchPerHit, tr("Pitch")},
         {Lane::TimingPerHit, tr("Timing")},
         {Lane::GatePerHit, tr("Gate")}};
  for(int i = 0; i < 4; i++)
  {
    const auto [bit, name] = spreads[i];
    auto box = new QCheckBox{name, perHit};
    connect(box, &QCheckBox::toggled, this, [this, lane, bit = bit](bool on) {
      m_controller->editLane(lane(), [bit, on](Lane& l) {
        l.randomPerHit = on ? (l.randomPerHit | bit) : (l.randomPerHit & ~bit);
      });
    });
    perHitRow->addWidget(box);
    m_perHit[i] = box;
  }
  form->addRow(perHit);
  m_perHitRows = {perHitLabel, perHit};

  // Generators write into the lane's steps, as one undo step.
  auto gen = new QLabel{tr("Generate"), panel};
  gen->setEnabled(false);
  form->addRow(gen);

  auto random = new QPushButton{tr("Random"), panel};
  random->setToolTip(tr("Notes at random, more of them on the beats"));
  connect(random, &QPushButton::clicked, this, [this, lane] {
    m_controller->randomize(lane());
  });
  form->addRow(random);

  m_pulses = new QSpinBox{panel};
  m_pulses->setRange(0, Pattern::maxLength);
  m_pulses->setValue(4);
  m_pulses->setToolTip(tr("Notes to spread over the lane"));
  form->addRow(tr("Hits"), m_pulses);

  m_rotation = new QSpinBox{panel};
  m_rotation->setRange(-Pattern::maxLength, Pattern::maxLength);
  m_rotation->setToolTip(tr("Steps the rhythm is turned later"));
  form->addRow(tr("Rotation"), m_rotation);

  m_combine = new QComboBox{panel};
  m_combine->addItem(tr("Replace the steps"), int(Combine::Replace));
  m_combine->addItem(tr("Add to the steps"), int(Combine::Add));
  m_combine->addItem(tr("Keep steps on hits"), int(Combine::Mask));
  form->addRow(m_combine);

  auto euclid = new QPushButton{tr("Euclidean"), panel};
  euclid->setToolTip(tr("Spread the hits as evenly as possible over the lane"));
  const auto generate = [this, lane] {
    m_controller->euclidean(
        lane(), m_pulses->value(), m_rotation->value(),
        Combine(m_combine->currentData().toInt()));
  };
  connect(euclid, &QPushButton::clicked, this, generate);
  form->addRow(euclid);
  return panel;
}

void Editor::updateLanePanel()
{
  if(!m_model || !m_laneLength
     || !ossia::valid_index(m_model->currentPattern(), m_model->patterns()))
    return;
  const auto& p = m_model->patterns()[m_model->currentPattern()];
  const int lane = m_view->selectedLane();
  if(!ossia::valid_index(lane, p.lanes))
    return;
  const Lane& l = p.lanes[lane];

  QSignalBlocker b0{m_laneLength}, b1{m_laneDivision}, b2{m_laneVelocity},
      b3{m_perHit[0]}, b4{m_perHit[1]}, b5{m_perHit[2]}, b6{m_perHit[3]};
  m_perHit[0]->setChecked(l.randomPerHit & Lane::VelocityPerHit);
  m_perHit[1]->setChecked(l.randomPerHit & Lane::PitchPerHit);
  m_perHit[2]->setChecked(l.randomPerHit & Lane::TimingPerHit);
  m_perHit[3]->setChecked(l.randomPerHit & Lane::GatePerHit);
  if(m_addAccent)
  {
    m_addAccent->setEnabled(!hasLane(p, accentLane));
    m_addSlide->setEnabled(!hasLane(p, slideLane));
  }
  // An accent or a slide strikes nothing: no hits to spread over, and only
  // the accent has a depth.
  for(auto w : m_perHitRows)
    w->setVisible(!isControlLane(l));
  m_laneVelocity->setVisible(l.note != slideLane);
  if(auto label = m_laneForm->labelForField(m_laneVelocity))
  {
    label->setVisible(l.note != slideLane);
    static_cast<QLabel*>(label)->setText(l.note == accentLane ? tr("Depth") : tr("Velocity"));
  }
  m_laneLength->setValue(l.length);
  m_laneDivision->setValue(l.division);
  m_laneVelocity->setValue(int(std::lround(l.velocity * 127.f)));
}

void Editor::showStepMenu(int lane, int step, QPoint screen)
{
  if(!m_model || !ossia::valid_index(m_model->currentPattern(), m_model->patterns()))
    return;
  const auto& p = m_model->patterns()[m_model->currentPattern()];
  if(!ossia::valid_index(lane, p.lanes))
    return;
  const StepParams& sp = stepParams(p.lanes[lane], step);

  QMenu menu;
  auto title = menu.addAction(tr("Step %1 plays").arg(step + 1));
  title->setEnabled(false);
  const auto add = [&](QMenu& m, const QString& text, Condition c, int a, int b) {
    auto act = m.addAction(text);
    act->setCheckable(true);
    act->setChecked(
        sp.condition == c
        && (c != Condition::Cycle || (sp.cycleA == a && sp.cycleB == b)));
    connect(act, &QAction::triggered, this, [this, lane, step, c, a, b] {
      m_controller->setCondition(lane, step, c, a, b);
    });
  };
  add(menu, tr("Always"), Condition::Always, 1, 2);
  add(menu, tr("Only during a fill"), Condition::Fill, 1, 2);
  add(menu, tr("Except during a fill"), Condition::NotFill, 1, 2);
  add(menu, tr("Only the first time"), Condition::First, 1, 2);
  add(menu, tr("Except the first time"), Condition::NotFirst, 1, 2);
  auto cycles = menu.addMenu(tr("Every few passes"));
  for(int b = 2; b <= 8; b++)
  {
    auto sub = cycles->addMenu(tr("Out of %1").arg(b));
    for(int a = 1; a <= b; a++)
      add(*sub, tr("Pass %1 of %2").arg(a).arg(b), Condition::Cycle, a, b);
  }
  menu.addSeparator();
  connect(
      menu.addAction(tr("Reset the step's parameters")), &QAction::triggered, this,
      [this, lane, step] {
    m_controller->editLane(lane, [step](Lane& l) {
      if(ossia::valid_index(step, l.params))
        l.params[step] = StepParams{};
    });
  });
  menu.exec(screen);
}

void Editor::setRings(bool b)
{
  // No step selection on rings.
  m_select->setEnabled(!b);
  if(b)
  {
    m_select->setChecked(false);
    m_view->setSelectMode(false);
    m_view->clearSelection();
  }
  m_view->setRings(b);
}

void Editor::copy()
{
  if(!m_controller->copySelection(*m_view))
    m_controller->status(tr("Select steps or lanes to copy"));
}

void Editor::paste()
{
  if(!m_controller->pasteInto(*m_view))
    m_controller->paste();
}

void Editor::clear()
{
  if(!m_controller->clearSelection(*m_view))
    m_controller->status(tr("Select steps or lanes to clear"));
}

void Editor::addShortcuts()
{
  // The full view: the tools, the lane panel and the main view are apart. The
  // others are actions of the application there.
  std::vector<QWidget*> widgets{this};
  if(!m_graphics)
  {
    widgets.push_back(m_lanePanel);
    if(auto scene = m_view->scene())
      for(auto view : scene->views())
        widgets.push_back(view);
  }
  const auto addTo = [this](QWidget* w, QKeySequence k, auto f) {
    auto s = new QShortcut{k, w};
    s->setContext(Qt::WidgetWithChildrenShortcut);
    connect(s, &QShortcut::activated, this, f);
    if(w != this)
      connect(this, &QObject::destroyed, s, &QObject::deleteLater);
  };
  for(auto w : widgets)
  {
    addTo(w, m_controller->moveUpShortcut, [this] {
      m_controller->moveLane(m_view->selectedLane(), -1);
    });
    addTo(w, m_controller->moveDownShortcut, [this] {
      m_controller->moveLane(m_view->selectedLane(), 1);
    });
  }
  const auto escape = [this] {
    // Not from a field: Escape is then for the text
    const auto focus = QApplication::focusWidget();
    const bool field = qobject_cast<QLineEdit*>(focus)
                       || qobject_cast<QAbstractSpinBox*>(focus);
    // Asked again for the process shown alone, the main view leaves it
    if(!m_view->clearSelection() && !m_graphics && !field && m_model)
      Process::showFullView(*m_model);
  };
  addTo(this, Qt::Key_Escape, escape);
  if(!m_graphics)
  {
    addTo(m_lanePanel, Qt::Key_Escape, escape);
    return;
  }

  const auto add = [&](QKeySequence k, auto f) { addTo(this, k, f); };
  add(QKeySequence::Copy, [this] { copy(); });
  add(QKeySequence::Paste, [this] { paste(); });
  const auto selected
      = [this] { return m_view->selection().valid() || !m_view->selectedLanes().empty(); };
  add(QKeySequence::Cut, [this, selected] {
    if(selected())
    {
      copy();
      clear();
    }
  });
  add(QKeySequence::Delete, [this, selected] {
    if(selected())
      clear();
  });
  add(QKeySequence::SelectAll, [this] { m_view->selectAll(); });
}

Editor::~Editor()
{
  if(m_model && m_model->externalUI == this)
  {
    m_model->externalUI = nullptr;
    m_model->externalUIVisible(false);
  }
}

void Editor::resizeEvent(QResizeEvent* event)
{
  QWidget::resizeEvent(event);
  fitGrid();
}

void Editor::fitGrid()
{
  if(!m_graphics)
    return;
  const QSize sz = m_graphics->viewport()->size();
  m_view->setWidth(sz.width());
  m_view->setHeight(sz.height());
  const double h = std::max<double>(sz.height(), m_view->minimumHeight());
  m_view->setHeight(h);
  m_scene->setSceneRect(0, 0, sz.width(), h);
}

//! The viewport narrows when the scroll bar shows up: the grid follows.
bool Editor::eventFilter(QObject* watched, QEvent* event)
{
  if(m_graphics && watched == m_graphics->viewport() && event->type() == QEvent::Resize)
    fitGrid();
  return QWidget::eventFilter(watched, event);
}

void Editor::updateBank()
{
  if(!m_model)
    return;
  const int count = m_model->patterns().size();
  while(std::ssize(m_bankButtons) < count)
  {
    const int idx = m_bankButtons.size();
    auto b = new Button{QString::number(idx), {}, true, m_bank->parentWidget()};
    b->setCheckable(true);
    // Room for three digits in bold, so that nothing moves when the playing
    // or shown pattern changes.
    QFont bold = b->font();
    bold.setBold(true);
    b->setFixedWidth(QFontMetrics{bold}.horizontalAdvance(QStringLiteral("000")) + 14);
    connect(b, &QToolButton::clicked, this, [this, idx] {
      m_controller->selectPattern(idx);
      updateBank();
    });
    m_bank->insertWidget(idx, b);
    m_bankButtons.push_back(b);
  }
  while(std::ssize(m_bankButtons) > count)
  {
    delete m_bankButtons.back();
    m_bankButtons.pop_back();
  }

  // The one shown is highlighted, the one playing is bold, the next one
  // underlined.
  for(int i = 0; i < count; i++)
  {
    auto b = m_bankButtons[i];
    b->setChecked(i == m_model->currentPattern());
    QFont f = b->font();
    f.setBold(i == m_playing);
    f.setUnderline(i == m_pending);
    b->setFont(f);
  }
  m_removePattern->setEnabled(count > 1);
}

void Editor::updatePatternControls()
{
  if(!m_model || !ossia::valid_index(m_model->currentPattern(), m_model->patterns()))
    return;
  const auto& p = m_model->patterns()[m_model->currentPattern()];
  QSignalBlocker b1{m_steps}, b2{m_rate};
  m_steps->setValue(p.length);
  m_rate->setValue(p.division);
}
}
