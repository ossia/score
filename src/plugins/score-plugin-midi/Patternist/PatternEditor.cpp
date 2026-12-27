#include "PatternEditor.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Style/GridStyle.hpp>
#include <Process/Style/Pixmaps.hpp>

#include <Scenario/Document/Interval/Scenes.hpp>

#include <Process/ProcessFactory.hpp>

#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/graphics/TextInBox.hpp>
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
#include <Patternist/PatternView.hpp>

namespace Patternist
{
namespace
{
constexpr int lane_panel_width = 190;
//! The widest headers, and steps that can still be aimed at
constexpr int min_grid_width = 200 + 16 * 10;
//! What the panel leaves to it once it is asked for anyway
constexpr int least_grid_width = 224;

//! A tool button that lights up under the mouse and while pressed or
//! checked, in the skin's colours. Drawn by hand rather than with a style
//! sheet: the deployment builds of Qt are configured with
//! QT_NO_STYLE_STYLESHEET, where setStyleSheet is not declared at all.
class Button final : public QToolButton
{
public:
  enum class Playing : char
  {
    No,
    Now,
    Next
  } playing{};
  //! In place of the text
  enum class Sign : char
  {
    None,
    Plus,
    Minus,
    Power
  } sign{};
  //! Of Sign::Power
  Scenario::FollowSign follow{};
  std::optional<Scenario::PatternTab> tab;
  //! A click on what launches the tab
  std::function<void()> launch;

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

  bool onLaunch(QPointF pos) const
  {
    return tab && Scenario::PatternTab::launchRect(rect()).contains(pos);
  }

  void mousePressEvent(QMouseEvent* event) override
  {
    if(event->button() != Qt::LeftButton || !onLaunch(event->position()))
      return QToolButton::mousePressEvent(event);
    m_launch = score::ButtonTile::Pressed;
    update();
  }

  void mouseMoveEvent(QMouseEvent* event) override
  {
    if(m_launch != score::ButtonTile::Pressed)
    {
      const auto now = !(event->buttons() & Qt::LeftButton) && onLaunch(event->position())
                           ? score::ButtonTile::Hovered
                           : score::ButtonTile::None;
      if(std::exchange(m_launch, now) != now)
        update();
      QToolButton::mouseMoveEvent(event);
    }
  }

  void mouseReleaseEvent(QMouseEvent* event) override
  {
    if(event->button() != Qt::LeftButton || m_launch != score::ButtonTile::Pressed)
      return QToolButton::mouseReleaseEvent(event);
    const bool over = onLaunch(event->position());
    m_launch = over ? score::ButtonTile::Hovered : score::ButtonTile::None;
    update();
    if(over && launch)
      launch();
  }

  void leaveEvent(QEvent* event) override
  {
    m_launch = score::ButtonTile::None;
    QToolButton::leaveEvent(event);
  }

  void paintEvent(QPaintEvent*) override
  {
    auto& skin = score::Skin::instance();
    const bool on = isDown() || isChecked();
    const bool hovered = underMouse() && isEnabled();
    QPainter p{this};
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setFont(font());
    if(m_filled && isEnabled() && !menuWidth())
    {
      const auto& style = Process::GridStyle::instance();
      const QRectF r{rect()};
      if(tab)
        tab->paint(p, r, on, hovered && m_launch == score::ButtonTile::None, m_launch);
      else
        style.toggle(p, r, text(), on, hovered);
      if(playing != Playing::No)
        style.playingMark(p, r, on, playing == Playing::Next);
      return;
    }
    using enum score::ButtonTile;
    score::paintButtonTile(
        p, QRectF{rect()}.adjusted(1., 1., -1., -1.), palette(),
        isDown()      ? Pressed
        : isChecked() ? On
        : hovered     ? Hovered
                      : None);
    if(sign == Sign::Power)
    {
      const bool lit = follow == Scenario::FollowSign::On;
      p.setOpacity(isEnabled() ? 1. : 0.5);
      Process::paintLinked(
          p, {std::floor(width() / 2.) + 0.5, std::floor(height() / 2.) + 0.5},
          Process::iconColor(
              lit ? Process::IconState::On : Process::IconState::Off,
              palette().color(QPalette::Window)),
          lit);
      return;
    }
    if(sign != Sign::None)
    {
      const auto ground = palette().color(QPalette::Window);
      const auto ink = isEnabled() && sign == Sign::Plus
                           ? Process::addColor(ground)
                           : Process::iconColor(
                                 isEnabled() ? Process::IconState::On
                                             : Process::IconState::Off,
                                 ground);
      const double x = std::round(width() / 2.), y = std::round(height() / 2.);
      p.fillRect(QRectF{x - 5.5, y - 1., 11., 2.}, ink);
      if(sign == Sign::Plus)
        p.fillRect(QRectF{x - 1., y - 5.5, 2., 11.}, ink);
      return;
    }
    p.setPen(
        !isEnabled()  ? skin.Gray.main.brush.color()
        : isChecked() ? score::accentInk(palette())
                      : skin.Light.main.brush.color());
    const int mw = menuWidth();
    score::drawTextIn(p, rect().adjusted(0, 0, -mw, 0), Qt::AlignHCenter, text());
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
  score::ButtonTile m_launch{};
};

//! A row of tools: those that have no room are in a menu at its end, from the
//! last one on.
class ToolRow final : public QWidget
{
public:
  explicit ToolRow(QWidget* parent)
      : QWidget{parent}
      , m_more{new Button{QStringLiteral("\u00BB"), Editor::tr("More tools"), true, this}}
  {
    m_more->setObjectName(QStringLiteral("MoreTools"));
    m_more->setPopupMode(QToolButton::InstantPopup);
    auto menu = new QMenu{m_more};
    menu->setToolTipsVisible(true);
    m_more->setMenu(menu);
    connect(menu, &QMenu::aboutToShow, this, [this, menu] { fill(*menu); });
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
  }

  //! @p always: it stays in the row whatever the width.
  void add(QWidget* w, bool always = false)
  {
    w->setParent(this);
    m_tools.push_back({w, std::exchange(m_space, 0), always, true, true});
    updateGeometry();
  }
  void addSpacing(int space) { m_space = space; }

  void setAvailable(const QWidget* w, bool b)
  {
    const auto it = ossia::find_if(m_tools, [w](const Tool& t) { return t.widget == w; });
    if(it == m_tools.end() || std::exchange(it->available, b) == b)
      return;
    updateGeometry();
    place();
  }

  QSize sizeHint() const override { return {widthOf(false), lineHeight()}; }
  QSize minimumSizeHint() const override
  {
    return {widthOf(true) + gap + m_more->sizeHint().width(), lineHeight()};
  }

private:
  static constexpr int gap = 2;
  struct Tool
  {
    QWidget* widget{};
    int space{};
    bool always{};
    bool available{};
    bool shown{};
    int width() const { return space + gap + widget->sizeHint().width(); }
  };

  int widthOf(bool always) const
  {
    int res = 0;
    for(const auto& t : m_tools)
      if(t.available && (t.always || !always))
        res += t.width();
    return std::max(0, res - gap);
  }

  int lineHeight() const
  {
    int res = m_more->sizeHint().height();
    for(const auto& t : m_tools)
      res = std::max(res, t.widget->sizeHint().height());
    return res;
  }

  void place()
  {
    const bool all = widthOf(false) <= width();
    int room = width() + gap - widthOf(true) - gap;
    if(!all)
      room -= m_more->sizeHint().width() + gap;
    bool fits = true;
    Tool* last{};
    for(auto& t : m_tools)
    {
      if(!t.available || t.always)
      {
        t.shown = t.available;
        continue;
      }
      if(!all)
      {
        room -= t.width();
        fits &= room >= 0;
      }
      t.shown = fits;
      if(fits)
        last = &t;
    }
    // The title of tools that are all in the menu
    if(!all && last && qobject_cast<QLabel*>(last->widget))
      last->shown = false;

    int x = 0;
    for(auto& t : m_tools)
    {
      t.widget->setVisible(t.shown);
      if(!t.shown)
        continue;
      const QSize size = t.widget->sizeHint();
      x += t.space;
      t.widget->setGeometry(x, (height() - size.height()) / 2, size.width(), size.height());
      x += size.width() + gap;
    }
    m_more->setVisible(!all);
    const QSize size = m_more->sizeHint();
    m_more->setGeometry(x, (height() - size.height()) / 2, size.width(), size.height());
  }

  void fill(QMenu& menu)
  {
    menu.clear();
    int groups = 0;
    for(const auto& t : m_tools)
    {
      groups += t.space > 0;
      const auto button = qobject_cast<QToolButton*>(t.widget);
      if(!t.available || t.shown || !button)
        continue;
      if(std::exchange(groups, 0) > 0 && !menu.isEmpty())
        menu.addSeparator();
      // A sign alone says too little there
      const auto tip = button->toolTip();
      const auto text = button->text();
      auto act = menu.addAction(
          ossia::any_of(text, [](QChar c) { return c.isLetter(); }) ? text : tip.section('\n', 0, 0));
      act->setToolTip(tip);
      act->setEnabled(button->isEnabled());
      act->setCheckable(button->isCheckable());
      act->setChecked(button->isChecked());
      connect(act, &QAction::triggered, button, &QAbstractButton::click);
      if(button->menu())
        menu.addActions(button->menu()->actions());
    }
  }

  void resizeEvent(QResizeEvent* event) override
  {
    QWidget::resizeEvent(event);
    place();
  }
  bool event(QEvent* event) override
  {
    if(event->type() == QEvent::LayoutRequest || event->type() == QEvent::Show)
    {
      updateGeometry();
      place();
    }
    return QWidget::event(event);
  }

  std::vector<Tool> m_tools;
  Button* m_more{};
  int m_space{};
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
  m_blinking.setInterval(Scenario::scene_blink_period);
  connect(&m_blinking, &QTimer::timeout, this, [this] {
    for(auto b : m_bankButtons)
      if(const auto& tab = static_cast<Button*>(b)->tab;
         tab && tab->look == Scenario::SceneLook::Waiting)
        b->update();
  });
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
  m_room = new QSpacerItem{0, 0, QSizePolicy::Minimum, QSizePolicy::Fixed};
  lay->addItem(m_room);

  // Pattern bank
  {
    auto row = new QHBoxLayout;
    row->setSpacing(2);
    m_bankLabel = new QLabel{this};
    row->addWidget(m_bankLabel);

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
    area->setMinimumWidth(30);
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

    m_name = new QLineEdit{this};
    m_name->setPlaceholderText(tr("Name"));
    m_name->setToolTip(tr("The name of the pattern shown"));
    m_name->setMaxLength(64);
    m_name->setMinimumWidth(40);
    m_name->setMaximumWidth(120);
    connect(m_name, &QLineEdit::editingFinished, this, [this] {
      m_controller->renameTab(m_controller->shownTab(), m_name->text());
    });
    row->addWidget(m_name);

    auto dup = new Button{QStringLiteral("+"), tr("Duplicate the pattern"), false, this};
    dup->sign = Button::Sign::Plus;
    connect(
        dup, &QToolButton::clicked, this, [this] { m_controller->addTab(); });
    m_addPattern = dup;
    // After the last tab, as over the lanes in the small views
    m_bank->insertWidget(0, dup);
    auto follow = new Button{{}, {}, false, this};
    follow->sign = Button::Sign::Power;
    follow->setObjectName(QStringLiteral("FollowScenes"));
    m_follow = follow;
    connect(m_follow, &QToolButton::clicked, this, [this] {
      if(m_model)
        Scenario::toggleFollowsScenes(
            *m_model->patternSelect, score::IDocument::documentContext(*m_model));
    });
    m_bank->insertWidget(1, follow);
    auto remove = new Button{QStringLiteral("-"), tr("Remove the pattern"), false, this};
    remove->sign = Button::Sign::Minus;
    m_removePattern = remove;
    connect(m_removePattern, &QToolButton::clicked, this, [this] {
      m_controller->removeTab();
    });
    row->addWidget(m_removePattern);

    m_showLanePanel = new Button{
        tr("Lane"), tr("The steps, rate, velocity and hits of the selected lane"), true,
        this};
    m_showLanePanel->setObjectName(QStringLiteral("ShowLanePanel"));
    m_showLanePanel->setCheckable(true);
    m_showLanePanel->hide();
    connect(m_showLanePanel, &QToolButton::toggled, this, &Editor::fitLanePanel);
    row->addWidget(m_showLanePanel);
    lay->addLayout(row);
  }

  // Pattern tools
  {
    auto row = new ToolRow{this};
    const auto add = [&](const QString& text, const QString& tip, auto f) {
      auto b = toolButton(text, tip, this);
      connect(b, &QToolButton::clicked, this, f);
      row->add(b);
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
    add(tr("Random steps"), tr("Fill the pattern at random"),
        [this] { m_controller->randomize(); });
    row->addSpacing(12);

    row->add(new QLabel{tr("Transpose"), this});
    const std::pair<int, QString> moves[]
        = {{-12, tr("Every lane's note an octave down")},
           {-1, tr("Every lane's note a semitone down")},
           {1, tr("Every lane's note a semitone up")},
           {12, tr("Every lane's note an octave up")}};
    for(const auto& [semitones, tip] : moves)
      add(semitones > 0 ? QStringLiteral("+%1").arg(semitones) : QString::number(semitones),
          tip, [this, semitones = semitones] { m_controller->transpose(semitones); });
    row->addSpacing(12);

    row->add(new QLabel{tr("Steps"), this}, true);
    m_steps = new QSpinBox{this};
    m_steps->setRange(1, Pattern::maxLength);
    m_steps->setKeyboardTracking(false);
    connect(m_steps, &QSpinBox::valueChanged, this, [this](int v) {
      m_controller->setLength(v);
    });
    row->add(m_steps, true);

    row->add(new QLabel{tr("Rate"), this}, true);
    m_rate = new QSpinBox{this};
    m_rate->setRange(1, 64);
    m_rate->setPrefix(QStringLiteral("1/"));
    m_rate->setToolTip(tr("Steps per whole note"));
    m_rate->setKeyboardTracking(false);
    connect(m_rate, &QSpinBox::valueChanged, this, [this](int v) {
      m_controller->setDivision(v);
    });
    row->add(m_rate, true);
    row->addSpacing(12);

    const auto updateScenes = [this] {
      if(m_model)
        updateBank();
    };
    const auto updateTabs = [this] {
      updateBank();
      updatePatternControls();
    };
    Scenario::onScenesChanged(model, *this, [this, updateTabs] {
      updateTabs();
      fitGrid();
    });
    connect(
        model.patternSelect.get(), &Process::Port::cablesChanged, this, updateTabs);
    connect(
        model.patternSelect.get(), &Process::Port::addressChanged, this, updateTabs);
    Scenario::onSceneStatusChanged(model, *this, updateScenes);
    connect(
        model.patternSelect.get(), &Process::Inlet::sceneFollowChanged, this,
        updateTabs);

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

    m_status = new QLabel{this};
    m_status->setEnabled(false);
    m_status->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto clearStatus = new QTimer{this};
    clearStatus->setSingleShot(true);
    connect(clearStatus, &QTimer::timeout, m_status, &QLabel::clear);
    m_controller->status = [this, clearStatus](const QString& text) {
      m_status->setText(text);
      clearStatus->start(2500);
    };
    auto line = new QHBoxLayout;
    line->addWidget(row);
    line->addWidget(m_status, 1);
    lay->addLayout(line);
  }

  // The full view's grid: its presenter turns its edits into commands and
  // gives it the main view's menu.
  if(grid)
  {
    m_view = grid;
    connect(m_view, &View::fieldRandomized, this, [this](int lane, int f) {
      m_controller->randomizeField(
          StepField(f), lane,
          lane >= 0 ? m_view->editedSteps() : std::vector<int>{});
    });
    connect(m_view, &View::fieldReset, this, [this](int lane, int f) {
      m_controller->resetField(
          StepField(f), lane,
          lane >= 0 ? m_view->editedSteps() : std::vector<int>{});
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
    auto grid = new Scenario::TimeGridWatcher{model, this};
    con(model, &ProcessModel::timeGridChanged, grid, &Scenario::TimeGridWatcher::update);
    connect(grid, &Scenario::TimeGridWatcher::changed, m_view, &View::setTimeGrid);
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
      m_controller->randomizeField(
          StepField(f), lane,
          lane >= 0 ? m_view->editedSteps() : std::vector<int>{});
    });
    connect(m_view, &View::fieldReset, this, [this](int lane, int f) {
      m_controller->resetField(
          StepField(f), lane,
          lane >= 0 ? m_view->editedSteps() : std::vector<int>{});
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
  con(model, &ProcessModel::shownPatternChanged, this, [this] {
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
    updateBank();
    for(auto b : findChildren<QToolButton*>())
      b->update();
  });

  m_view->rename = [name = QPointer{m_name}] {
    if(!name)
      return;
    name->setFocus(Qt::ShortcutFocusReason);
    name->selectAll();
  };
  m_controller->selectLanesIn(*m_view);
  if(!grid)
    m_controller->duplicateShortcut = QKeySequence{Qt::CTRL | Qt::Key_D};
  addShortcuts();
  updateBank();
  updatePatternControls();
  updateLanePanel();
  QTimer::singleShot(0, this, [this] { fitGrid(); });
}

//! Beside the grid, as long as that leaves room for the steps.
void Editor::fitLanePanel()
{
  const bool fits = width() >= lane_panel_width + min_grid_width;
  m_showLanePanel->setVisible(!fits);
  const bool asked = !fits && m_showLanePanel->isChecked();
  m_lanePanel->setVisible(fits || asked);
  // What it is in grows for them if it is smaller
  const int least = asked ? least_grid_width + lane_panel_width : 0;
  if(m_room->sizeHint().width() != least)
  {
    m_room->changeSize(least, 0, QSizePolicy::Minimum, QSizePolicy::Fixed);
    layout()->invalidate();
  }
}

QWidget* Editor::makeLanePanel()
{
  auto panel = new QGroupBox{tr("Lane"), this};
  panel->setFixedWidth(lane_panel_width);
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

  auto random = new QPushButton{tr("Random steps"), panel};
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
     || !ossia::valid_index(m_model->shownPattern(), m_model->patterns()))
    return;
  const auto& p = m_model->patterns()[m_model->shownPattern()];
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
  if(!m_model || !ossia::valid_index(m_model->shownPattern(), m_model->patterns()))
    return;
  const auto& p = m_model->patterns()[m_model->shownPattern()];
  if(!ossia::valid_index(lane, p.lanes))
    return;
  const StepParams& sp = stepParams(p.lanes[lane], step);

  QMenu menu;
  m_model->shown().hold(menu);
  auto title = menu.addAction(tr("Step %1 plays").arg(step + 1));
  title->setEnabled(false);
  Process::addConditions(menu, sp, [this, lane, step](Condition c, int a, int b) {
    m_controller->setCondition(lane, step, c, a, b);
  });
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
  add(QKeySequence::Cut, [this] {
    if(m_controller->copySelection(*m_view))
      m_controller->cutSelection(*m_view);
  });
  add(QKeySequence::Delete, [this] { m_controller->removeSelection(*m_view); });
  add(QKeySequence::SelectAll, [this] {
    m_controller->pickPattern(false);
    m_view->selectAll();
  });
  add(m_controller->duplicateShortcut, [this] { m_view->duplicateAsked(); });
  add(Qt::Key_F2, [this] { m_view->rename(); });
}

void Editor::showEvent(QShowEvent* event)
{
  if(m_model)
    m_held = m_model->shown().hold();
  QWidget::showEvent(event);
}

void Editor::hideEvent(QHideEvent* event)
{
  m_held.reset();
  QWidget::hideEvent(event);
}

Editor::~Editor()
{
  m_name->disconnect(this);
  if(m_model)
    m_model->disconnect(this);
  if(m_model && m_model->externalUI == this)
  {
    m_model->externalUI = nullptr;
    m_model->externalUIVisible(false);
  }
}

void Editor::resizeEvent(QResizeEvent* event)
{
  QWidget::resizeEvent(event);
  fitLanePanel();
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
  auto tabs = m_controller->tabs();
  Scenario::updateLooks(tabs, *m_model->patternSelect, m_playing, m_pending);
  if(const bool blinks = Scenario::waits(tabs); blinks != m_blinking.isActive())
    blinks ? m_blinking.start() : m_blinking.stop();
  const int count = int(tabs.size());
  while(std::ssize(m_bankButtons) < count)
  {
    const int idx = m_bankButtons.size();
    auto b = new Button{QString::number(idx), {}, true, m_bank->parentWidget()};
    b->setCheckable(true);
    b->setMouseTracking(true);
    b->launch = [this, idx] { m_controller->launchTab(idx); };
    connect(b, &QToolButton::clicked, this, [this, idx] {
      m_controller->selectTab(idx);
      updateBank();
    });
    b->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(b, &QWidget::customContextMenuRequested, this, [this, b, idx](QPoint pos) {
      if(!m_model)
        return;
      QMenu menu;
      m_model->shown().hold(menu);
      // An action can take the button away
      const QPoint screen = b->mapToGlobal(pos);
      m_controller->fillPatternMenu(menu, idx);
      menu.exec(screen);
    });
    m_bank->insertWidget(idx, b);
    m_bankButtons.push_back(b);
  }
  while(std::ssize(m_bankButtons) > count)
  {
    delete m_bankButtons.back();
    m_bankButtons.pop_back();
  }

  m_waiting = Scenario::waitingPattern(*m_model->patternSelect);
  for(int i = 0; i < count; i++)
  {
    auto b = static_cast<Button*>(m_bankButtons[i]);
    const auto& tab = tabs[i];
    const int n = tab.pattern;
    b->setText(tab.text);
    b->setToolTip(tab.toolTip);
    b->tab = tab;
    b->setFixedWidth(int(tab.width(122.)));
    b->playing = n < 0 || tab.look != Scenario::SceneLook::None
                                                     ? Button::Playing::No
                 : n == m_playing                    ? Button::Playing::Now
                 : n == m_pending || n == m_waiting ? Button::Playing::Next
                                                     : Button::Playing::No;
    b->setChecked(n >= 0 && n == m_model->shownPattern());
    b->update();
  }
  m_removePattern->setEnabled(count > 1);
  const bool scenes = !tabs.empty() && tabs.front().scene;
  m_bankLabel->setText(scenes ? tr("Scenes") : tr("Patterns"));
  m_addPattern->setToolTip(scenes ? tr("Add a scene") : tr("Duplicate the pattern"));
  m_removePattern->setToolTip(scenes ? tr("Remove the scene") : tr("Remove the pattern"));
  const auto sign = Scenario::followSign(*m_model->patternSelect);
  static_cast<Button*>(m_follow)->follow = sign;
  m_follow->setVisible(sign != Scenario::FollowSign::None);
  m_follow->setEnabled(sign != Scenario::FollowSign::Set);
  m_follow->setToolTip(Scenario::followHelp(*m_model->patternSelect));
  m_follow->update();
}

void Editor::updatePatternControls()
{
  if(!m_model || !ossia::valid_index(m_model->shownPattern(), m_model->patterns()))
    return;
  const auto& p = m_model->patterns()[m_model->shownPattern()];
  QSignalBlocker b1{m_steps}, b2{m_rate};
  m_steps->setValue(p.length);
  m_rate->setValue(p.division);
  const auto tabs = m_controller->tabs();
  const int shown = m_controller->shownTab();
  const auto name = ossia::valid_index(shown, tabs) ? tabs[shown].name : p.name;
  if(m_name->text() != name)
    m_name->setText(name);
}
}
