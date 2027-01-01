#include "Editor.hpp"

#include <score/document/DocumentContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>
#include <core/presenter/DocumentManager.hpp>

#include <Gfx/Settings/Model.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/tools/FilePath.hpp>
#include <score/widgets/SpinBoxes.hpp>

#include <Threedim/SceneEditor/AssetCache.hpp>
#include <Threedim/SceneEditor/Commands.hpp>
#include <Threedim/SceneEditor/Process.hpp>
#include <Threedim/SceneEditor/SceneView.hpp>

#include <QCheckBox>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QCursor>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace Gfx::SceneEditor
{
namespace
{
/**
 * A number box that is dragged, as the number boxes of the score's nodes
 * are: press on it and move up or down, as far as wanted (the pointer is
 * hidden and held in place, so the screen's edge is no limit), faster moves
 * going further. Shift: slowly; Ctrl: in whole steps. A click without a move
 * types a value as in any number box.
 */
class DragSpinBox final : public score::MaxRangeSpinBox<score::TemplatedSpinBox<double>>
{
public:
  DragSpinBox()
  {
    setButtonSymbols(QAbstractSpinBox::NoButtons);
    lineEdit()->installEventFilter(this);
    lineEdit()->setCursor(Qt::SizeVerCursor);
    setToolTip(QObject::tr(
        "Drag up or down to change (Shift: slowly, Ctrl: in steps); click to type a value"));
  }
  ~DragSpinBox() override { endDrag(); }

  QLineEdit* text() const { return lineEdit(); }

  //! Where the keyboard goes once a drag is over, or a value is entered or
  //! given up; nowhere when unset.
  std::function<void()> done;

  //! With a comma or a point, whichever the language writes: the other one is
  //! not a separator of thousands to be left out.
  QValidator::State validate(QString& input, int& pos) const override
  {
    input = withDecimalPoint(std::move(input));
    return QDoubleSpinBox::validate(input, pos);
  }
  double valueFromText(const QString& text) const override
  {
    return QDoubleSpinBox::valueFromText(withDecimalPoint(text));
  }

protected:
  bool event(QEvent* ev) override
  {
    // The box has the keyboard, for the line in it.
    if(ev->type() == QEvent::ShortcutOverride
       && static_cast<QKeyEvent*>(ev)->key() == Qt::Key_Escape)
    {
      ev->accept();
      return true;
    }
    return keyboardEvent(ev) || QDoubleSpinBox::event(ev);
  }

  bool eventFilter(QObject* o, QEvent* ev) override
  {
    if(o != lineEdit())
      return QDoubleSpinBox::eventFilter(o, ev);
    switch(ev->type())
    {
      case QEvent::MouseButtonPress:
      {
        auto* me = static_cast<QMouseEvent*>(ev);
        // While a value is being typed, the mouse is the text's. (Not by
        // the focus: a press gives it before it gets here.)
        if(me->button() != Qt::LeftButton || m_typing || !isEnabled())
          break;
        m_pressed = true;
        m_press = m_last = me->globalPosition();
        return true;
      }
      case QEvent::MouseMove:
      {
        if(!m_pressed)
          break;
        auto* me = static_cast<QMouseEvent*>(ev);
        const QPointF now = me->globalPosition();
        if(!m_dragging)
        {
          if(std::abs(now.y() - m_press.y()) < 3.)
            return true;
          m_dragging = true;
          m_value = value();
          m_last = now;
          QGuiApplication::setOverrideCursor(Qt::BlankCursor);
          // The keyboard too, for the time of the drag: Escape, and the
          // focus going away, are how a drag ends without its release.
          lineEdit()->setFocus(Qt::MouseFocusReason);
          return true;
        }
        // Up is more.
        const double dy = m_last.y() - now.y();
        // Back to where it was pressed: there is always room to go on.
        QCursor::setPos(m_press.toPoint());
        m_last = QCursor::pos() == m_press.toPoint() ? QPointF{m_press.toPoint()} : now;
        if(dy == 0.)
          return true;
        const double slow = (me->modifiers() & Qt::ShiftModifier) ? 0.1 : 1.;
        m_value += singleStep() * slow * dy * 0.25 * (1. + std::abs(dy) / 8.);
        m_value = std::clamp(m_value, minimum(), maximum());
        const double step = singleStep();
        setValue(
            (me->modifiers() & Qt::ControlModifier) && step > 0.
                ? std::round(m_value / step) * step
                : m_value);
        return true;
      }
      case QEvent::MouseButtonRelease:
      {
        if(!m_pressed || static_cast<QMouseEvent*>(ev)->button() != Qt::LeftButton)
          break;
        m_pressed = false;
        if(m_dragging)
        {
          endDrag();
          // One undo step for the whole drag; and the box is no longer
          // being edited, so that it follows the node again.
          editingFinished();
          leave();
        }
        else
        {
          m_typing = true;
          lineEdit()->setFocus(Qt::MouseFocusReason);
          lineEdit()->selectAll();
        }
        return true;
      }
      case QEvent::WindowDeactivate:
      case QEvent::UngrabMouse:
      case QEvent::Hide:
        // Another window, a popup: the release will not come here.
        stopDrag();
        break;
      default:
        if(keyboardEvent(ev))
          return true;
        break;
    }
    return QDoubleSpinBox::eventFilter(o, ev);
  }

private:
  QString withDecimalPoint(QString text) const
  {
    const QString point = locale().decimalPoint();
    return text.replace(QLatin1Char(point == QLatin1String(",") ? '.' : ','), point);
  }

  void leave()
  {
    if(done)
      done();
    else
      clearFocus();
  }

  //! The keys that end what is done in the box, and the keyboard going away.
  bool keyboardEvent(QEvent* ev)
  {
    if(ev->type() == QEvent::FocusOut)
    {
      m_typing = false;
      stopDrag();
      return false;
    }
    if(ev->type() != QEvent::KeyPress)
      return false;
    switch(static_cast<QKeyEvent*>(ev)->key())
    {
      case Qt::Key_Escape:
        if(m_dragging)
        {
          stopDrag();
        }
        else
        {
          // The value there was: nothing is entered on leaving.
          lineEdit()->setModified(false);
          setValue(value());
        }
        leave();
        return true;
      case Qt::Key_Return:
      case Qt::Key_Enter:
        stopDrag();
        interpretText();
        editingFinished();
        leave();
        return true;
      default:
        return false;
    }
  }

  void endDrag()
  {
    if(!m_dragging)
      return;
    m_dragging = false;
    QGuiApplication::restoreOverrideCursor();
  }
  //! A drag that ends without the button coming up here: the pointer is
  //! given back, and what was dragged so far is one undo step.
  void stopDrag()
  {
    m_pressed = false;
    if(!m_dragging)
      return;
    endDrag();
    editingFinished();
  }

  QPointF m_press, m_last;
  double m_value{};
  bool m_pressed{false}, m_dragging{false};
  //! Clicked into: a value is being typed, until the box is left.
  bool m_typing{false};
};

//! The files an Asset node can show, for a file dialog.
QString assetFilter()
{
  return QObject::tr("3D files (*.obj *.gltf *.glb *.fbx *.ply *.stl *.off *.usd *.usda *.usdc "
                     "*.usdz *.vdb *.nvdb *.splat *.spz);;All files (*)");
}

//! The list of nodes: dropping a row on another makes it its child.
class NodeTree final : public QTreeWidget
{
public:
  std::function<void(int32_t node, int32_t parent)> onReparent;

protected:
  void dropEvent(QDropEvent* ev) override
  {
    auto* moved = currentItem();
    auto* target = itemAt(ev->position().toPoint());
    if(moved && onReparent)
    {
      int32_t parent = -1;
      if(target)
      {
        // On a row: into it. Between rows: next to them.
        if(dropIndicatorPosition() == QAbstractItemView::OnItem)
          parent = target->data(0, Qt::UserRole).toInt();
        else if(target->parent())
          parent = target->parent()->data(0, Qt::UserRole).toInt();
      }
      onReparent(moved->data(0, Qt::UserRole).toInt(), parent);
    }
    // The list is rebuilt from the scene: nothing for the widget to move.
    ev->setDropAction(Qt::IgnoreAction);
    ev->accept();
  }
};

//! A small picture for each kind of node, in the list.
QIcon kindIcon(NodeKind kind)
{
  static std::array<QIcon, nodeKindCount> icons;
  QIcon& icon = icons[std::size_t(kind)];
  if(!icon.isNull())
    return icon;
  QPixmap pm{32, 32};
  pm.fill(Qt::transparent);
  QPainter p{&pm};
  p.setRenderHint(QPainter::Antialiasing, true);
  p.setPen(QPen{QColor(205, 205, 210), 2.4});
  switch(kind)
  {
    case NodeKind::Cube: p.drawRect(7, 7, 18, 18); break;
    case NodeKind::Sphere: p.drawEllipse(6, 6, 20, 20); break;
    case NodeKind::Plane:
      p.drawPolygon(QPolygonF{{QPointF{4, 22}, QPointF{12, 10}, QPointF{28, 10}, QPointF{20, 22}}});
      break;
    case NodeKind::Cylinder:
      p.drawEllipse(8, 5, 16, 7);
      p.drawLine(8, 9, 8, 24);
      p.drawLine(24, 9, 24, 24);
      p.drawArc(8, 20, 16, 7, 180 * 16, 180 * 16);
      break;
    case NodeKind::Cone:
      p.drawLine(16, 4, 6, 24);
      p.drawLine(16, 4, 26, 24);
      p.drawArc(6, 20, 20, 7, 180 * 16, 180 * 16);
      break;
    case NodeKind::Torus:
      p.drawEllipse(4, 9, 24, 14);
      p.drawEllipse(11, 13, 10, 5);
      break;
    case NodeKind::Light:
      p.setPen(QPen{QColor(250, 215, 110), 2.4});
      p.drawEllipse(11, 11, 10, 10);
      for(int i = 0; i < 8; i++)
      {
        const double a = 0.785398 * i;
        p.drawLine(QPointF{16 + 8 * std::cos(a), 16 + 8 * std::sin(a)},
                   QPointF{16 + 12 * std::cos(a), 16 + 12 * std::sin(a)});
      }
      break;
    case NodeKind::Camera:
      p.setPen(QPen{QColor(130, 195, 250), 2.4});
      p.drawRect(4, 10, 16, 12);
      p.drawPolygon(QPolygonF{{QPointF{20, 16}, QPointF{28, 10}, QPointF{28, 22}}});
      break;
    case NodeKind::Asset:
      p.setPen(QPen{QColor(200, 185, 235), 2.4});
      p.drawPolygon(QPolygonF{{QPointF{16, 4}, QPointF{27, 10}, QPointF{27, 22}, QPointF{16, 28},
                               QPointF{5, 22}, QPointF{5, 10}}});
      p.drawLine(16, 16, 16, 28);
      p.drawLine(16, 16, 5, 10);
      p.drawLine(16, 16, 27, 10);
      break;
    case NodeKind::Input:
      p.setPen(QPen{QColor(140, 215, 160), 2.4});
      p.drawEllipse(13, 8, 16, 16);
      p.drawLine(2, 16, 19, 16);
      p.drawLine(19, 16, 14, 11);
      p.drawLine(19, 16, 14, 21);
      break;
    case NodeKind::Part:
      p.setPen(QPen{QColor(120, 185, 140), 2.4});
      p.drawRect(5, 5, 22, 22);
      p.drawRect(15, 15, 12, 12);
      break;
    case NodeKind::Empty:
      p.setPen(QPen{QColor(160, 160, 165), 2.4});
      p.drawLine(16, 5, 16, 27);
      p.drawLine(5, 16, 27, 16);
      p.drawLine(9, 23, 23, 9);
      break;
  }
  p.end();
  return icon = QIcon{pm};
}

//! An eye, open or shut: whether a node shows.
QIcon eyeIcon(bool open)
{
  static QIcon icons[2];
  static bool made = false;
  if(!made)
  {
    for(int k = 0; k < 2; k++)
    {
      QPixmap pm{32, 32};
      pm.fill(Qt::transparent);
      QPainter p{&pm};
      p.setRenderHint(QPainter::Antialiasing, true);
      p.setPen(QPen{k ? QColor(210, 210, 215) : QColor(110, 110, 115), 2.4});
      QPainterPath lid;
      lid.moveTo(4, 16);
      lid.quadTo(16, 4, 28, 16);
      if(k)
      {
        lid.quadTo(16, 28, 4, 16);
        p.drawPath(lid);
        p.setBrush(QColor(210, 210, 215));
        p.drawEllipse(QPointF{16, 16}, 4, 4);
      }
      else
      {
        QPainterPath shut;
        shut.moveTo(4, 14);
        shut.quadTo(16, 26, 28, 14);
        p.drawPath(shut);
      }
      p.end();
      icons[k] = QIcon{pm};
    }
    made = true;
  }
  return icons[open ? 1 : 0];
}
}

Editor::Editor(Model& model, const score::DocumentContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_model{model}
    , m_dispatcher{ctx.commandStack}
    , m_context{ctx}
    , m_files{ctx}
{
  setWindowTitle(tr("Scene Editor"));
  // Closed is gone: the process makes another one when asked again.
  setAttribute(Qt::WA_DeleteOnClose);
  auto lay = new QVBoxLayout{this};
  lay->setContentsMargins(4, 4, 4, 4);
  lay->setSpacing(4);

  // The bar: add, gizmo, frame, duplicate, delete.
  auto bar = new QHBoxLayout;
  bar->setSpacing(4);
  auto add = new QToolButton;
  add->setText(tr("Add"));
  add->setPopupMode(QToolButton::InstantPopup);
  auto menu = new QMenu{add};
  for(auto k : {NodeKind::Cube, NodeKind::Sphere, NodeKind::Plane, NodeKind::Cylinder,
                NodeKind::Cone, NodeKind::Torus, NodeKind::Light, NodeKind::Camera,
                NodeKind::Empty})
  {
    if(k == NodeKind::Light || k == NodeKind::Empty)
      menu->addSeparator();
    menu->addAction(kindName(k), this, [this, k] { addNode(k); });
  }
  menu->addSeparator();
  menu->addAction(tr("Asset file..."), this, [this] {
    const QStringList files
        = QFileDialog::getOpenFileNames(this, tr("Add assets"), {}, assetFilter());
    if(!files.isEmpty())
      addAssets(files, m_view->placementPoint(m_view->rect().center()));
  });
  // What the process receives while the score plays: the node gets an inlet.
  menu->addAction(tr("Input"), this, [this] { addNode(NodeKind::Input); })
      ->setToolTip(tr(
          "A place for a scene or a geometry made by another process: the node gets an "
          "inlet, and what is connected to it is shown there while the score plays"));
  m_addPart = menu->addAction(tr("Part of an input"), this, [this] { addNode(NodeKind::Part); });
  m_addPart->setToolTip(tr(
      "Moves or hides some of the nodes the selected Input receives, named by their "
      "path in what comes in. Select an Input node first"));
  connect(menu, &QMenu::aboutToShow, this, [this] {
    const auto* sel = m_model.scene().find(m_selected);
    m_addPart->setEnabled(
        sel && (sel->kind == NodeKind::Input || sel->kind == NodeKind::Part));
  });
  menu->setToolTipsVisible(true);
  add->setMenu(menu);
  m_addButton = add;
  bar->addWidget(add);
  bar->addSpacing(12);

  const char* modeNames[4] = {"All", "Move", "Rotate", "Scale"};
  const char* modeTips[4]
      = {"Move, rotate and scale handles together (T)", "Move (W)", "Rotate (E)",
         "Scale (R)"};
  for(int i = 0; i < 4; i++)
  {
    // The style shows the checked state of push buttons only.
    auto b = new QPushButton;
    b->setFlat(true);
    b->setText(tr(modeNames[i]));
    b->setToolTip(tr(modeTips[i]));
    b->setCheckable(true);
    b->setAutoExclusive(true);
    b->setChecked(i == 0);
    connect(b, &QPushButton::clicked, this, [this, i] { m_view->setMode(GizmoMode(i)); });
    m_modeButtons[i] = b;
    bar->addWidget(b);
  }
  m_axesButton = new QPushButton;
  m_axesButton->setFlat(true);
  m_axesButton->setText(tr("Own axes"));
  m_axesButton->setToolTip(
      tr("Move and rotate along the node's own axes instead of the world's (X)"));
  m_axesButton->setCheckable(true);
  connect(m_axesButton, &QPushButton::toggled, this, [this](bool b) {
    m_view->setLocalAxes(b);
  });
  bar->addWidget(m_axesButton);
  bar->addSpacing(12);
  auto frame = new QToolButton;
  frame->setText(tr("Frame"));
  connect(frame, &QToolButton::clicked, this, [this] { m_view->frame(); });
  bar->addWidget(frame);
  auto doDuplicate = [this] { duplicateSelected(); };
  auto doDelete = [this] { deleteSelected(); };
  bar->addSpacing(12);
  m_shading = new QComboBox;
  m_shading->addItems({tr("Wireframe"), tr("Solid"), tr("Material")});
  m_shading->setCurrentIndex(int(ShadingMode::Material));
  m_shading->setToolTip(
      tr("How the view draws the shapes (Z: next, Shift+Z: wireframe on and off).\n"
         "Wireframe: the edges. Solid: one grey, the shapes alone. Material: colours and textures."));
  m_shading->setFocusPolicy(Qt::NoFocus);
  connect(m_shading, &QComboBox::activated, this, [this](int i) {
    m_view->setShading(ShadingMode(i));
  });
  bar->addWidget(m_shading);
  bar->addStretch(1);
  bar->addWidget(new QLabel{tr("View angle")});
  auto fov = new DragSpinBox;
  fov->done = [this] { m_view->setFocus(); };
  fov->setRange(10, 120);
  fov->setDecimals(0);
  fov->setSingleStep(5);
  fov->setSuffix(QStringLiteral("°"));
  fov->setToolTip(tr("Field of view of this editing view (not of the scene's cameras)"));
  bar->addWidget(fov);
  lay->addLayout(bar);

  auto split = new QSplitter{Qt::Horizontal};
  auto tree = new NodeTree;
  m_tree = tree;
  m_tree->setHeaderHidden(true);
  m_tree->setMinimumWidth(130);
  // The name, then an eye: whether the node shows.
  m_tree->setColumnCount(2);
  m_tree->header()->setStretchLastSection(false);
  m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  m_tree->header()->setSectionResizeMode(1, QHeaderView::Fixed);
  m_tree->header()->resizeSection(1, 26);
  m_tree->setIconSize(QSize{16, 16});
  m_tree->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
  m_tree->setDragEnabled(true);
  m_tree->setAcceptDrops(true);
  m_tree->setDropIndicatorShown(true);
  m_tree->setDragDropMode(QAbstractItemView::InternalMove);
  m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
  tree->onReparent = [this](int32_t node, int32_t parent) { moveUnder(node, parent); };
  connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* it, int column) {
    // The eye.
    if(column != 1 || m_refreshing)
      return;
    const int32_t id = it->data(0, Qt::UserRole).toInt();
    SceneData s = m_model.scene();
    if(auto* n = s.find(id))
    {
      n->visible = !n->visible;
      apply(s, false);
    }
  });
  connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* it, int column) {
    // A name typed in the list.
    if(column != 0 || m_refreshing)
      return;
    const int32_t id = it->data(0, Qt::UserRole).toInt();
    const QString name = it->text(0).trimmed();
    SceneData s = m_model.scene();
    auto* n = s.find(id);
    if(!n || name.isEmpty() || name == n->name)
    {
      // Refused: the list shows the name there is.
      m_rows.clear();
      refreshTree();
      return;
    }
    n->name = name;
    apply(s, false);
  });
  connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
    // On nothing: the menu is not for a node selected before.
    auto* it = m_tree->itemAt(pos);
    select(it ? it->data(0, Qt::UserRole).toInt() : -1);
    showMenu(m_tree->viewport()->mapToGlobal(pos));
  });
  connect(m_tree, &QTreeWidget::currentItemChanged, this,
          [this](QTreeWidgetItem* it, QTreeWidgetItem*) {
    if(m_refreshing)
      return;
    select(it ? it->data(0, Qt::UserRole).toInt() : -1);
  });
  split->addWidget(m_tree);

  m_view = new Viewport;
  m_view->painter().locate = m_builder.locate
      = [this](const QString& stored) { return assetFile(stored); };
  m_view->onSelected = [this](int32_t id) { select(id); };
  m_view->onEdited = [this](const SceneData& s) { apply(s, true); };
  m_view->onEditFinished = [this] { commit(); };
  m_view->onDeleteRequested = doDelete;
  m_view->onDuplicateRequested = doDuplicate;
  m_view->onModeChanged = [this](GizmoMode m) { m_modeButtons[int(m)]->setChecked(true); };
  m_view->onLocalAxesChanged = [this](bool b) {
    QSignalBlocker block{m_axesButton};
    m_axesButton->setChecked(b);
  };
  m_view->onEditCancelled = [this] {
    // Escape during a drag: the scene as it was, and nothing to undo.
    if(m_pending)
    {
      editIsOver();
      m_dispatcher.rollback();
      m_context.document.commandStack().endPendingEdit();
      placeLoaded();
    }
    // What the drag did may already be a step of the history: the view goes
    // back to the scene there is, not to where the drag started.
    m_view->setScene(m_model.scene());
  };
  m_view->onFilesDropped = [this](const QStringList& files, QVector3D at) {
    addAssets(files, at);
  };
  m_view->onContextMenu = [this](QPoint at) { showMenu(at); };
  m_view->onShadingChanged = [this](ShadingMode m) {
    QSignalBlocker block{m_shading};
    m_shading->setCurrentIndex(int(m));
  };
  // The picture of the view: the scene through the renderer of the Geometry
  // viewer, in the graphics API the application is set to.
  m_sceneView = std::make_unique<SceneView>(
      score::AppContext().settings<Gfx::Settings::Model>().graphicsApiEnum());
  m_view->onRender = [this](const ViewRequest& r) {
    // While the score plays: the picture the running graph has of what goes
    // out, with what the Input nodes receive. Until its first picture, and
    // when this process does not play, the scene of the document drawn here.
    if(auto* live = m_model.liveView())
      if(QImage img = live->render(r); !img.isNull())
        return img;
    return m_sceneView->render(r);
  };
  // What comes in moves on its own: the view is painted again at a steady,
  // modest rate while the process plays, and only then.
  m_liveTimer = new QTimer{this};
  m_liveTimer->setInterval(1000 / 30);
  connect(m_liveTimer, &QTimer::timeout, this, [this] {
    auto* live = m_model.liveView();
    const bool running = live && live->running();
    // Once more when it no longer does: back to the scene drawn here.
    if((std::exchange(m_liveRunning, running) || running) && m_view->isVisible())
      m_view->update();
  });
  auto followLive = [this] {
    if(m_model.liveView())
      m_liveTimer->start();
    else
      m_liveTimer->stop();
    m_view->update();
  };
  connect(&m_model, &Model::liveViewChanged, this, followLive);
  followLive();
  connect(&AssetCache::instance(), &AssetCache::changed, this, [this] {
    // A file finished loading: it has a shape now, and a size to rest it by.
    if(!placeLoaded())
      publish();
    refreshProperties();
  });
  fov->setValue(m_view->camera().fov);
  connect(fov, &QDoubleSpinBox::valueChanged, this, [this](double v) {
    m_view->setViewFov(float(v));
  });
  split->addWidget(m_view);

  auto scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setMinimumWidth(230);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  auto side = new QWidget;
  auto sideLayout = new QVBoxLayout{side};
  sideLayout->setContentsMargins(0, 0, 0, 0);
  m_nothing = new QLabel{tr("Nothing selected")};
  m_nothing->setAlignment(Qt::AlignCenter);
  m_nothing->setMargin(12);
  sideLayout->addWidget(m_nothing);
  sideLayout->addWidget(makeProperties());
  sideLayout->addStretch(1);
  scroll->setWidget(side);
  split->addWidget(scroll);
  split->setStretchFactor(0, 0);
  split->setStretchFactor(1, 1);
  split->setStretchFactor(2, 0);
  // The view takes what the two side panels leave, also when the editor is a
  // tab of the main window rather than a window of its own.
  split->setSizes({190, 100000, 290});
  lay->addWidget(split, 1);

  // Undo, redo, or another view of the same process: follow the model.
  connect(&m_model, &Model::sceneChanged, this, [this] {
    publish();
    m_view->setScene(m_model.scene());
    if(!m_model.scene().find(m_selected))
      m_selected = -1;
    refreshTree();
    refreshProperties();
  });

  // Ended before the document is written: what the file holds is then the
  // state after that edit, in the history too.
  connect(
      &ctx.app.docManager, &score::DocumentManager::documentAboutToBeSaved, this,
      [this](score::Document* doc) {
    if(doc != &m_context.document)
      return;
    finishTyping();
    commit();
  });

  // Keys of the whole editor. Not shortcuts: the application has its own on
  // some of them (undo, redo, copy, cut, paste), and in a tab or a panel of
  // its window two shortcuts on one key cancel each other. The editor claims
  // these keys instead (see event()), in its own window or not, and answers
  // them alone. Text being typed in a field keeps its own keys: a field
  // claims them first.
  auto key = [this](QKeySequence seq, auto&& f) {
    m_keys.emplace_back(seq, std::forward<decltype(f)>(f));
  };
  key(QKeySequence::Copy, [this] { copySelected(); });
  key(QKeySequence::Cut, [this] {
    copySelected();
    deleteSelected();
  });
  key(QKeySequence::Paste, [this] { pasteCopied(); });
  key(Qt::CTRL | Qt::Key_D, [this] { duplicateSelected(); });
  key(Qt::CTRL | Qt::Key_G, [this] { groupSelected(); });
  key(Qt::Key_F2, [this] { renameSelected(); });
  key(Qt::SHIFT | Qt::Key_A, [this] { m_addButton->showMenu(); });
  // Undo and redo reach the document also when this is a window of its own.
  key(QKeySequence::Undo, [this] {
    commit();
    auto& stack = m_context.document.commandStack();
    if(stack.canUndo())
      stack.undo();
  });
  key(QKeySequence::Redo, [this] {
    commit();
    auto& stack = m_context.document.commandStack();
    if(stack.canRedo())
      stack.redo();
  });
  // The node list answers the view's keys (W, E, R, F, H, Delete...), and
  // both give the editor's keys to the editor before they use them.
  m_tree->installEventFilter(this);
  m_view->installEventFilter(this);
  for(auto* b : {add, frame})
    b->setFocusPolicy(Qt::NoFocus);
  for(auto* b : m_modeButtons)
    b->setFocusPolicy(Qt::NoFocus);
  m_axesButton->setFocusPolicy(Qt::NoFocus);
  add->setToolTip(tr("Add a node (Shift+A, or right click in the view)"));
  frame->setToolTip(tr("Frame the selection, or everything when nothing is selected (F); everything: A"));

  publish();
  m_view->setScene(m_model.scene());
  m_view->frameAll();
  refreshTree();
  refreshProperties();
  resize(1280, 760);
  // The first to have the keyboard, once this is shown.
  m_view->setFocus();
}

Editor::~Editor()
{
  if(m_model.externalUI == this)
  {
    closeEdit();
    m_model.externalUI = nullptr;
    m_model.externalUIVisible(false);
  }
  else if(m_pending)
  {
    // The model goes, and what was being done to it with it.
    editIsOver();
    m_dispatcher.rollback_without_undo();
    m_context.document.commandStack().endPendingEdit();
  }
  // The view asks it for its picture.
  m_view->onRender = {};
}

void Editor::closeEvent(QCloseEvent* event)
{
  // Nothing done here is lost: what is being typed or dragged.
  finishTyping();
  commit();
  QWidget::closeEvent(event);
}

void Editor::publish()
{
  if(m_sceneView)
    m_sceneView->setScene(m_builder.build(m_model.scene()));
}

void Editor::renameSelected()
{
  if(auto* row = rowOf(m_selected))
  {
    m_tree->setFocus();
    m_tree->editItem(row, 0);
  }
}

QTreeWidgetItem* Editor::rowOf(int32_t id) const
{
  if(id < 0)
    return nullptr;
  const auto isIt = [id](QTreeWidgetItem* row) {
    return row && row->data(0, Qt::UserRole).toInt() == id;
  };
  if(auto* current = m_tree->currentItem(); isIt(current))
    return current;
  for(QTreeWidgetItemIterator it{m_tree}; *it; ++it)
    if(isIt(*it))
      return *it;
  return nullptr;
}

void Editor::showMenu(QPoint globalPos)
{
  const auto* sel = m_model.scene().find(m_selected);
  // The selection can change before an entry is picked: each is for the node
  // the menu was opened on.
  const auto with = [this, id = sel ? sel->id : -1](auto f) {
    return [this, id, f] {
      if(m_selected != id)
        select(id);
      f();
    };
  };
  QMenu menu{this};
  if(auto* add = m_addButton->menu())
  {
    auto* sub = menu.addMenu(tr("Add"));
    sub->addActions(add->actions());
  }
  menu.addSeparator();
  menu.addAction(sel ? tr("Frame\tF") : tr("Frame everything\tF"), this, with([this] { m_view->frame(); }));
  if(sel)
  {
    menu.addSeparator();
    menu.addAction(tr("Rename\tF2"), this, with([this] { renameSelected(); }));
    menu.addAction(tr("Duplicate\tCtrl+D"), this, with([this] { duplicateSelected(); }));
    menu.addAction(tr("Copy\tCtrl+C"), this, with([this] { copySelected(); }));
    menu.addAction(tr("Cut\tCtrl+X"), this, with([this] {
      copySelected();
      deleteSelected();
    }));
  }
  auto* paste = menu.addAction(tr("Paste\tCtrl+V"), this, with([this] { pasteCopied(); }));
  paste->setEnabled(canPaste());
  if(sel)
  {
    menu.addAction(tr("Put in a new group\tCtrl+G"), this, with([this] { groupSelected(); }));
    menu.addAction(sel->visible ? tr("Hide\tH") : tr("Show\tH"), this, with([this] {
      editSelected([](SceneData&, SceneNode& n) { n.visible = !n.visible; });
    }));
    if(sel->kind == NodeKind::Camera)
    {
      menu.addAction(tr("Look through this camera"), this, with([this] {
        m_view->viewThrough(m_selected);
      }));
      if(!sel->activeCamera)
        menu.addAction(tr("Make it the active camera"), this, with([this] {
          editSelected([](SceneData& s, SceneNode& n) { s.setActiveCamera(n.id); });
        }));
    }
    menu.addSeparator();
    menu.addAction(tr("Delete\tDel"), this, with([this] { deleteSelected(); }));
  }
  menu.exec(globalPos);
}

void Editor::apply(const SceneData& scene, bool ongoing)
{
  // An edit made at once is a command of its own, made from the scene as it is
  // now: the one of a drag only keeps the last scene it is given, not what
  // else goes away with a node (its cables). Nor does a drag go on with the
  // edit that added files.
  const bool closed = (!ongoing || m_placing >= 0) && closeEdit();
  // Otherwise nothing changed, and there is nothing to undo.
  if(m_pending || scene != m_model.scene())
  {
    if(ongoing)
      openEdit();
    m_dispatcher.submit<SetSceneEditorScene>(m_model, scene);
    if(!ongoing)
      m_dispatcher.commit();
  }
  if(closed)
    placeLoaded();
}

void Editor::openEdit()
{
  if(m_pending)
    return;
  m_pending = true;
  auto& stack = m_context.document.commandStack();
  stack.beginPendingEdit();
  m_aboutToChange = connect(&stack, &score::CommandStack::aboutToChange, this, [this] {
    closeEdit();
    // Not from inside the change of the history that asked for this.
    QMetaObject::invokeMethod(this, [this] { placeLoaded(); }, Qt::QueuedConnection);
  });
}

void Editor::editIsOver()
{
  m_pending = false;
  m_placing = -1;
  disconnect(m_aboutToChange);
}

bool Editor::closeEdit()
{
  if(!m_pending)
    return false;
  editIsOver();
  m_dispatcher.commit();
  m_context.document.commandStack().endPendingEdit();
  return true;
}

void Editor::commit()
{
  // The files that finished loading during this edit have been waiting.
  if(closeEdit())
    placeLoaded();
}

template <typename F>
void Editor::editNode(int32_t id, F&& f, bool ongoing)
{
  if(m_refreshing)
    return;
  SceneData s = m_model.scene();
  auto* n = s.find(id);
  if(!n)
    return;
  f(s, *n);
  apply(s, ongoing);
}

template <typename F>
void Editor::editSelected(F&& f, bool ongoing)
{
  editNode(m_selected, std::forward<F>(f), ongoing);
}

bool Editor::isTyping() const
{
  return std::any_of(m_fields.begin(), m_fields.end(), [](const auto& field) {
    return field.first->isModified();
  });
}

void Editor::finishTyping()
{
  for(auto& [text, box] : m_fields)
  {
    if(!text->isModified())
      continue;
    if(box)
    {
      box->interpretText();
      box->editingFinished();
    }
    else
    {
      text->editingFinished();
    }
  }
}

void Editor::select(int32_t id)
{
  // What was being typed or dragged is for the previous node, and is its own
  // undo step.
  if(id != m_selected)
    finishTyping();
  commit();
  show(id);
}

void Editor::show(int32_t id)
{
  m_selected = m_model.scene().find(id) ? id : -1;
  m_view->setSelected(m_selected);
  // The row of the tree, without the tree telling us back.
  m_refreshing = true;
  m_tree->setCurrentItem(rowOf(m_selected));
  m_refreshing = false;
  refreshProperties();
}

namespace
{
//! Puts a node where the editing view is, looking its way. The view is in
//! world space, the node in its parent's: through the parents' inverse, and
//! for the rotation through their rotation alone, without their scale.
void placeAtView(const SceneData& s, SceneNode& n, const ViewCamera& view)
{
  const QMatrix4x4 parent = s.parentWorldMatrix(n.id);
  n.position = parent.inverted().map(view.eye());
  QMatrix3x3 r;
  for(int c = 0; c < 3; c++)
  {
    const QVector3D col = parent.column(c).toVector3D().normalized();
    r(0, c) = col.x();
    r(1, c) = col.y();
    r(2, c) = col.z();
  }
  n.rotation = (QQuaternion::fromRotationMatrix(r).inverted()
                * QQuaternion::fromEulerAngles(view.eulerRotation()))
                   .toEulerAngles();
}
}

void Editor::addNode(NodeKind kind)
{
  SceneData s = m_model.scene();
  // Under the selected group, else at the root.
  const auto* sel = s.find(m_selected);
  int32_t parent = sel && sel->kind == NodeKind::Empty ? sel->id : -1;
  if(kind == NodeKind::Part)
  {
    // Under the Input node it is a part of: the selected one, or the one of
    // the selected part.
    if(!sel || (sel->kind != NodeKind::Input && sel->kind != NodeKind::Part))
      return;
    parent = sel->kind == NodeKind::Input ? sel->id : sel->parent;
  }
  const int32_t id = s.add(kind, parent);
  auto* n = s.find(id);
  if(kind == NodeKind::Camera)
  {
    // A new camera sees what the editing view sees, in a group too.
    placeAtView(s, *n, m_view->camera());
    n->fov = m_view->camera().fov;
  }
  else if(kind == NodeKind::Input || kind == NodeKind::Part)
  {
    // Where it is: what comes in is not moved until the node is.
  }
  else if(n->parent == -1)
  {
    // Where the view is looking, on the ground for a shape, above it for a light.
    n->position = m_view->camera().target;
    n->position.setY(n->isPrimitive() && kind != NodeKind::Plane ? 0.5f : kind == NodeKind::Light ? 3.f : 0.f);
  }
  // Next to what is there already, not in it.
  if(n->isPrimitive() || kind == NodeKind::Light)
    s.moveApart(id, {1.5f, 0.f, 0.f});
  apply(s, false);
  select(id);
}

namespace
{
//! What Ctrl+C puts on the clipboard: a node and what is under it, as a scene,
//! for every Scene Editor of this score or another.
const QString nodes_mime = QStringLiteral("application/x-score-scene-nodes");
}

bool Editor::canPaste() const
{
  const auto* mime = QGuiApplication::clipboard()->mimeData();
  return mime && mime->hasFormat(nodes_mime);
}

void Editor::duplicateSelected()
{
  SceneData s = m_model.scene();
  const int32_t id = s.duplicate(m_selected);
  if(id < 0)
    return;
  apply(s, false);
  select(id);
}

void Editor::deleteSelected()
{
  if(!m_model.scene().find(m_selected))
    return;
  SceneData s = m_model.scene();
  s.remove(m_selected);
  apply(s, false);
  select(-1);
}

void Editor::copySelected()
{
  SceneData copied;
  copied.nodes = m_model.scene().subtree(m_selected);
  if(copied.nodes.empty())
    return;
  // The files themselves: a path from the folder of this document names
  // nothing, or something else, in another one.
  for(auto& n : copied.nodes)
    n.assetPath = assetFile(n.assetPath);
  auto mime = std::make_unique<QMimeData>();
  mime->setData(nodes_mime, sceneToJson(copied));
  QGuiApplication::clipboard()->setMimeData(mime.release());
}

void Editor::pasteCopied()
{
  if(!canPaste())
    return;
  auto copied = sceneFromJson(QGuiApplication::clipboard()->mimeData()->data(nodes_mime));
  if(!copied || copied->nodes.empty())
    return;
  for(auto& n : copied->nodes)
    n.assetPath = score::relativizeFilePath(n.assetPath, m_context);
  SceneData s = m_model.scene();
  // Next to what is selected: under the same parent, or in a selected group.
  // A Part goes in the Input it is pasted on.
  int32_t parent = -1;
  if(const auto* sel = s.find(m_selected))
  {
    const auto in = copied->nodes.front().kind == NodeKind::Part ? NodeKind::Input
                                                                 : NodeKind::Empty;
    parent = sel->kind == in ? sel->id : sel->parent;
  }
  const int32_t id = s.paste(copied->nodes, parent);
  if(id < 0)
    return;
  s.moveApart(id, {0.5f, 0.f, 0.5f});
  apply(s, false);
  select(id);
}

void Editor::groupSelected()
{
  SceneData s = m_model.scene();
  const auto* sel = s.find(m_selected);
  if(!sel)
    return;
  // A Part is under its Input and nowhere else.
  if(sel->kind == NodeKind::Part)
    return;
  // A group where the node is, with the node in it, unmoved.
  const int32_t node = sel->id;
  const int32_t group = s.add(NodeKind::Empty, sel->parent);
  auto* n = s.find(node);
  s.find(group)->position = n->position;
  n->position = {};
  n->parent = group;
  apply(s, false);
  select(group);
}

void Editor::moveUnder(int32_t node, int32_t parent)
{
  SceneData s = m_model.scene();
  const auto* n = s.find(node);
  if(!n || n->parent == parent)
    return;
  if(s.reparent(node, parent))
  {
    apply(s, false);
    return;
  }
  const auto* p = s.find(parent);
  if(p && s.canHold(parent, n->kind) && !s.isUnder(parent, node))
    QToolTip::showText(
        QCursor::pos(),
        tr("\"%1\" would be deformed under \"%2\", which is not scaled evenly.\n"
           "Put both in a group instead, or give \"%2\" the same scale on its three axes.")
            .arg(n->name, p->name),
        this);
}

const std::function<void()>* Editor::keyAction(const QKeyEvent& event) const
{
  const auto mods = event.modifiers()
                    & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier
                       | Qt::MetaModifier);
  const QKeySequence pressed{QKeyCombination{mods, Qt::Key(event.key())}};
  for(const auto& [seq, action] : m_keys)
    if(seq == pressed)
      return &action;
  return nullptr;
}

bool Editor::event(QEvent* event)
{
  switch(event->type())
  {
    case QEvent::ShortcutOverride:
      // Asked before any shortcut is looked up: ours, not a shortcut.
      if(keyAction(*static_cast<QKeyEvent*>(event)))
      {
        event->accept();
        return true;
      }
      break;
    case QEvent::KeyPress:
      if(const auto* action = keyAction(*static_cast<QKeyEvent*>(event)))
      {
        (*action)();
        event->accept();
        return true;
      }
      break;
    default:
      break;
  }
  return QWidget::event(event);
}

bool Editor::eventFilter(QObject* watched, QEvent* event)
{
  if((watched == m_tree || watched == m_view) && event->type() == QEvent::KeyPress)
  {
    // Before the list (which copies the text of a row) and the view (whose
    // letters are tools) take them.
    if(const auto* action = keyAction(*static_cast<QKeyEvent*>(event)))
    {
      (*action)();
      return true;
    }
  }
  if(watched == m_tree && event->type() == QEvent::KeyPress)
  {
    auto* ev = static_cast<QKeyEvent*>(event);
    // The list keeps the keys it moves with.
    switch(ev->key())
    {
      case Qt::Key_Up:
      case Qt::Key_Down:
      case Qt::Key_Left:
      case Qt::Key_Right:
      case Qt::Key_PageUp:
      case Qt::Key_PageDown:
      case Qt::Key_Home:
      case Qt::Key_Tab:
      case Qt::Key_Backtab:
        return false;
      default:
        break;
    }
    if(m_view->handleKey(ev))
      return true;
  }
  if(event->type() == QEvent::Wheel && qobject_cast<QComboBox*>(watched))
  {
    // For the panel it is in, which scrolls.
    event->ignore();
    return true;
  }
  if((event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride)
     && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape)
  {
    if(auto* text = qobject_cast<QLineEdit*>(watched))
    {
      // What the node has, and nothing entered on leaving.
      event->accept();
      if(event->type() == QEvent::KeyPress)
      {
        text->setModified(false);
        refreshProperties();
        m_view->setFocus();
      }
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

namespace
{
//! Its base on the point the node is at, centred on it: a file's origin can
//! be anywhere, and half of it under the floor is rarely what is meant.
void restOnBase(SceneNode& n, const LoadedAsset& asset)
{
  if(!asset.hasBounds())
    return;
  const QVector3D lo = asset.boundsMin, hi = asset.boundsMax;
  n.position -= QVector3D{0.5f * (lo.x() + hi.x()), lo.y(), 0.5f * (lo.z() + hi.z())};
}
}

void Editor::addAssets(const QStringList& files, QVector3D at)
{
  if(files.isEmpty())
    return;
  closeEdit();
  SceneData s = m_model.scene();
  QVector3D pos = at;
  int32_t first = -1, last = -1;
  bool loading = false;
  std::shared_ptr<const LoadedAsset> asset;
  for(const QString& file : files)
  {
    last = s.add(NodeKind::Asset);
    if(first < 0)
      first = last;
    auto* n = s.find(last);
    // As the document stores it: from its folder when the file is in it.
    n->assetPath = score::relativizeFilePath(file, m_context);
    n->position = pos;
    // The file's name, kept free among the nodes.
    const QString base = QFileInfo{assetFile(n->assetPath)}.completeBaseName();
    if(!base.isEmpty())
    {
      n->name.clear();
      n->name = s.freeName(base);
    }
    // Several files: side by side rather than one in another.
    pos += QVector3D{1.5f, 0.f, 0.f};
    asset = AssetCache::instance().get(assetFile(n->assetPath));
    if(asset)
    {
      restOnBase(*n, *asset);
    }
    else
    {
      m_adding.push_back(*n);
      loading = true;
    }
  }
  // While files load, the edit that adds their nodes goes on, so that it ends
  // with each on its base. Anything else that is done ends it before.
  apply(s, loading);
  if(loading)
  {
    m_placing = first;
    m_context.document.commandStack().enableActions();
  }
  // The fields and the view stay on the node a value is being typed for.
  if(!isTyping())
  {
    show(last);
    if(asset)
      frameIfFar(*asset);
  }
  if(!loading)
    placeLoaded();
}

bool Editor::placeLoaded()
{
  // Not into another edit in progress (a drag, a run of steps in a number
  // box): commit() comes back here.
  if(m_pending && m_placing < 0)
    return false;
  SceneData s = m_model.scene();
  bool waiting = false;
  std::shared_ptr<const LoadedAsset> selected;
  std::erase_if(m_adding, [&](const SceneNode& added) {
    // Of the edit in progress only.
    if(m_pending && added.id < m_placing)
      return false;
    const auto asset = AssetCache::instance().get(assetFile(added.assetPath));
    if(!asset)
    {
      waiting = true;
      return false;
    }
    // Where it was dropped still: not one that was moved since, or undone.
    auto* n = s.find(added.id);
    if(n && n->assetPath == added.assetPath && n->parent == added.parent
       && n->position == added.position && n->rotation == added.rotation
       && n->scale == added.scale)
    {
      restOnBase(*n, *asset);
      if(n->id == m_selected)
        selected = asset;
    }
    return true;
  });
  const bool changed = s != m_model.scene();
  if(m_pending)
  {
    if(changed)
      m_dispatcher.submit<SetSceneEditorScene>(m_model, s);
    if(!waiting)
      commit();
    else
      m_context.document.commandStack().enableActions();
  }
  else if(changed)
  {
    apply(s, false);
  }
  if(selected && !isTyping())
    frameIfFar(*selected);
  return changed;
}

void Editor::frameIfFar(const LoadedAsset& asset)
{
  if(!asset.hasBounds())
    return;
  // Far larger or smaller than what the view shows (other units): the view
  // goes to it rather than leaving it out of sight.
  const float radius = 0.5f * (asset.boundsMax - asset.boundsMin).length();
  const float shown = 0.5f * m_view->camera().heightAtTarget();
  if(radius > 4.f * shown || radius < shown / 60.f)
    m_view->frame();
}

void Editor::refreshTree()
{
  const auto& scene = m_model.scene();
  // Dragging a node changes numbers, not the tree: leave the tree alone then.
  const bool same = std::equal(
      m_rows.begin(), m_rows.end(), scene.nodes.begin(), scene.nodes.end(),
      [](const Row& row, const SceneNode& n) {
    return row.id == n.id && row.parent == n.parent && row.kind == n.kind
           && row.visible == n.visible && row.name == n.name;
  });
  if(same)
  {
    if(auto* found = rowOf(m_selected); found != m_tree->currentItem())
    {
      m_refreshing = true;
      m_tree->setCurrentItem(found);
      m_refreshing = false;
    }
    return;
  }
  m_rows.clear();
  m_rows.reserve(scene.nodes.size());
  for(const auto& n : scene.nodes)
    m_rows.push_back({n.id, n.parent, n.kind, n.visible, n.name});
  m_treeVersion++;

  m_refreshing = true;
  m_tree->clear();
  const SceneIndex index{scene};
  QTreeWidgetItem* current{};
  auto makeRow = [&](const SceneNode& n) {
    auto item = new QTreeWidgetItem;
    item->setText(0, n.name);
    item->setIcon(0, kindIcon(n.kind));
    item->setToolTip(0, kindName(n.kind));
    item->setData(0, Qt::UserRole, n.id);
    item->setFlags(item->flags() | Qt::ItemIsEditable | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled);
    item->setIcon(1, eyeIcon(n.visible));
    item->setToolTip(1, n.visible ? tr("Shown: click to hide (H)") : tr("Hidden: click to show (H)"));
    if(!n.visible)
      item->setForeground(0, QColor(140, 140, 140));
    if(n.id == m_selected)
      current = item;
    return item;
  };
  auto fill = [&](auto& self, int32_t node) -> QList<QTreeWidgetItem*> {
    QList<QTreeWidgetItem*> rows;
    for(int32_t child : index.children(node))
    {
      auto* row = makeRow(scene.nodes[child]);
      row->addChildren(self(self, child));
      rows.push_back(row);
    }
    return rows;
  };
  // Nodes whose parent is missing are shown at the root.
  m_tree->addTopLevelItems(fill(fill, -1));
  m_tree->expandAll();
  m_tree->setCurrentItem(current);
  m_refreshing = false;
}

void Editor::refreshParents(const SceneNode& n)
{
  const auto& scene = m_model.scene();
  if(std::exchange(m_parentsOf, {n.id, m_treeVersion}) != std::pair{n.id, m_treeVersion})
  {
    // Not itself, nor anything under it.
    const SceneIndex index{scene};
    std::vector<bool> under(scene.nodes.size());
    for(int32_t i : index.subtree(index.find(n.id)))
      under[i] = true;
    m_parent->clear();
    if(scene.canHold(-1, n.kind))
      m_parent->addItem(tr("(none)"), -1);
    for(std::size_t i = 0; i < scene.nodes.size(); i++)
      if(const auto& o = scene.nodes[i]; !under[i] && canBeUnder(o.kind, n.kind))
        m_parent->addItem(o.name, o.id);
  }
  m_parent->setCurrentIndex(std::max(0, m_parent->findData(n.parent)));
}

QPushButton* Editor::colorButton(
    std::function<QVector3D(const SceneNode&)> get,
    std::function<void(SceneNode&, QVector3D)> set)
{
  auto b = new QPushButton;
  b->setFixedHeight(22);
  connect(b, &QPushButton::clicked, this, [this, get, set] {
    const auto* n = m_model.scene().find(m_selected);
    if(!n)
      return;
    // The selection can change before the dialog is closed.
    const int32_t id = n->id;
    const QVector3D c = get(*n);
    const QColor picked = QColorDialog::getColor(
        QColor::fromRgbF(
            std::clamp(c.x(), 0.f, 1.f), std::clamp(c.y(), 0.f, 1.f), std::clamp(c.z(), 0.f, 1.f)),
        this);
    if(!picked.isValid())
      return;
    editNode(id, [&](SceneData&, SceneNode& node) {
      set(node, {float(picked.redF()), float(picked.greenF()), float(picked.blueF())});
    });
  });
  m_colorButtons.emplace_back(b, std::move(get));
  return b;
}

QWidget* Editor::makeProperties()
{
  m_properties = new QWidget;
  auto form = new QFormLayout{m_properties};
  form->setContentsMargins(6, 6, 6, 6);

  auto spin = [this](double lo, double hi, double step, int decimals) {
    auto s = new DragSpinBox;
    // Back to the view: its keys (undo among them) work at once.
    s->done = [this] { m_view->setFocus(); };
    s->setRange(lo, hi);
    s->setSingleStep(step);
    s->setDecimals(decimals);
    s->setKeyboardTracking(false);
    // Three of them share a row of a narrow panel: the range, not the box,
    // decides how many digits there can be.
    s->setMinimumWidth(44);
    s->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    // A run of steps in one box is one undo step, closed when the box is left.
    connect(s, &QDoubleSpinBox::editingFinished, this, [this, s] {
      s->text()->setModified(false);
      // Also sent by a field that is hidden while the fields are filled.
      if(!m_refreshing)
        commit();
    });
    m_fields.emplace_back(s->text(), s);
    return s;
  };
  auto textField = [this](std::function<void(const QString&)> enter) {
    auto t = new QLineEdit;
    connect(t, &QLineEdit::editingFinished, this, [this, t, enter = std::move(enter)] {
      t->setModified(false);
      if(m_refreshing)
        return;
      enter(t->text().trimmed());
      // What the node has: a value that was refused is not left there.
      refreshProperties();
    });
    // Entered: back to the view, as from a number box. Not from inside the
    // field, which is not done with the key.
    connect(
        t, &QLineEdit::returnPressed, m_view, [this] { m_view->setFocus(); },
        Qt::QueuedConnection);
    // Escape: see eventFilter.
    t->installEventFilter(this);
    m_fields.emplace_back(t, nullptr);
    return t;
  };
  auto row3 = [&](QDoubleSpinBox* boxes[3], double lo, double hi, double step, int dec,
                  std::function<void(SceneNode&, int, float)> set) {
    auto w = new QWidget;
    auto h = new QHBoxLayout{w};
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(2);
    // X in red, Y in green, Z in blue, as in the view.
    const QColor colours[3] = {QColor(240, 95, 95), QColor(125, 215, 100), QColor(100, 155, 250)};
    const char* letters[3] = {"X", "Y", "Z"};
    for(int i = 0; i < 3; i++)
    {
      boxes[i] = spin(lo, hi, step, dec);
      connect(boxes[i], &QDoubleSpinBox::valueChanged, this, [this, i, set](double v) {
        editSelected([&](SceneData&, SceneNode& n) { set(n, i, float(v)); }, true);
      });
      if(i > 0)
        h->addSpacing(3);
      auto letter = new QLabel{QLatin1String(letters[i])};
      QPalette pal = letter->palette();
      pal.setColor(QPalette::WindowText, colours[i]);
      letter->setPalette(pal);
      QFont bold = letter->font();
      bold.setBold(true);
      letter->setFont(bold);
      h->addWidget(letter);
      h->addWidget(boxes[i], 1);
    }
    return w;
  };
  auto scalar = [&](QDoubleSpinBox*& box, double lo, double hi, double step, int dec,
                    std::function<void(SceneNode&, float)> set) {
    box = spin(lo, hi, step, dec);
    connect(box, &QDoubleSpinBox::valueChanged, this, [this, set](double v) {
      editSelected([&](SceneData&, SceneNode& n) { set(n, float(v)); }, true);
    });
    return box;
  };

  m_name = textField([this](const QString& name) {
    if(!name.isEmpty())
      editSelected([&](SceneData&, SceneNode& n) { n.name = name; });
  });
  form->addRow(tr("Name"), m_name);

  m_visible = new QCheckBox;
  connect(m_visible, &QCheckBox::toggled, this, [this](bool b) {
    editSelected([&](SceneData&, SceneNode& n) { n.visible = b; });
  });
  form->addRow(tr("Visible"), m_visible);

  m_parent = new QComboBox;
  connect(m_parent, &QComboBox::activated, this, [this](int i) {
    moveUnder(m_selected, m_parent->itemData(i).toInt());
    // The parent there is, when that one was refused.
    refreshProperties();
  });
  form->addRow(tr("Parent"), m_parent);

  form->addRow(tr("Position"), row3(m_position, -100000, 100000, 0.1, 3,
                                    [](SceneNode& n, int i, float v) { n.position[i] = v; }));
  form->addRow(tr("Rotation"), row3(m_rotation, -360, 360, 5, 2,
                                    [](SceneNode& n, int i, float v) { n.rotation[i] = v; }));
  form->addRow(tr("Scale"), row3(m_scale, 0.001, 100000, 0.1, 3,
                                 [this](SceneNode& n, int i, float v) {
    // The three together, in the proportions they have.
    if(m_scaleLink->isChecked() && std::abs(n.scale[i]) > 1e-9f)
      n.scale *= v / n.scale[i];
    else
      n.scale[i] = v;
  }));
  m_scaleLink = new QCheckBox{tr("Keep proportions")};
  m_scaleLink->setChecked(true);
  m_scaleLink->setToolTip(tr("Changing one scale changes the other two by the same ratio"));
  form->addRow(QString{}, m_scaleLink);

  m_kindPages = new QStackedWidget;
  // 0: nothing (groups).
  m_kindPages->addWidget(new QWidget);
  {
    auto page = new QWidget;
    auto f = new QFormLayout{page};
    f->setContentsMargins(0, 8, 0, 0);
    m_color = colorButton(
        [](const SceneNode& n) { return n.color.toVector3D(); },
        [](SceneNode& n, QVector3D c) { n.color = QVector4D{c, n.color.w()}; });
    f->addRow(tr("Colour"), m_color);
    f->addRow(tr("Metallic"), scalar(m_metallic, 0, 1, 0.05, 2, [](SceneNode& n, float v) { n.metallic = v; }));
    f->addRow(tr("Roughness"), scalar(m_roughness, 0, 1, 0.05, 2, [](SceneNode& n, float v) { n.roughness = v; }));
    m_emissive = colorButton(
        [](const SceneNode& n) { return n.emissive; },
        [](SceneNode& n, QVector3D c) { n.emissive = c; });
    f->addRow(tr("Emissive"), m_emissive);
    f->addRow(tr("Emissive strength"), scalar(m_emissiveStrength, 0, 100000, 0.5, 2, [](SceneNode& n, float v) { n.emissiveStrength = v; }));
    m_kindPages->addWidget(page);
  }
  {
    auto page = new QWidget;
    auto f = new QFormLayout{page};
    f->setContentsMargins(0, 8, 0, 0);
    m_lightKind = new QComboBox;
    // The parameters of the Light process, under its names.
    m_lightKind->addItems({tr("Directional"), tr("Point"), tr("Spot"), tr("Rect"), tr("Disk"),
                           tr("Sphere"), tr("Dome")});
    connect(m_lightKind, &QComboBox::activated, this, [this](int i) {
      editSelected([&](SceneData&, SceneNode& n) { n.light = LightKind(i); });
    });
    f->addRow(tr("Mode"), m_lightKind);
    m_lightColor = colorButton(
        [](const SceneNode& n) { return n.lightColor; },
        [](SceneNode& n, QVector3D c) { n.lightColor = c; });
    f->addRow(tr("Colour"), m_lightColor);
    f->addRow(tr("Intensity"), scalar(m_intensity, 0, 1000000, 1, 2, [](SceneNode& n, float v) { n.intensity = v; }));
    f->addRow(tr("Range"), scalar(m_range, 0, 100000, 1, 2, [](SceneNode& n, float v) { n.range = v; }));
    m_lightDecay = new QComboBox;
    m_lightDecay->addItems({tr("None"), tr("Linear"), tr("Quadratic (physical)"), tr("Cubic")});
    connect(m_lightDecay, &QComboBox::activated, this, [this](int i) {
      editSelected([&](SceneData&, SceneNode& n) { n.decay = LightDecay(i); });
    });
    f->addRow(tr("Falloff"), m_lightDecay);
    f->addRow(tr("Inner cone °"), scalar(m_innerCone, 0, 90, 1, 1, [](SceneNode& n, float v) { n.innerCone = v; }));
    f->addRow(tr("Outer cone °"), scalar(m_outerCone, 0, 90, 1, 1, [](SceneNode& n, float v) { n.outerCone = v; }));
    f->addRow(tr("Width"), scalar(m_lightWidth, 0.01, 100, 0.1, 2, [](SceneNode& n, float v) { n.lightWidth = v; }));
    f->addRow(tr("Height"), scalar(m_lightHeight, 0.01, 100, 0.1, 2, [](SceneNode& n, float v) { n.lightHeight = v; }));
    f->addRow(tr("Radius"), scalar(m_lightRadius, 0.01, 100, 0.1, 2, [](SceneNode& n, float v) { n.lightRadius = v; }));
    m_castShadow = new QCheckBox;
    connect(m_castShadow, &QCheckBox::toggled, this, [this](bool b) {
      editSelected([&](SceneData&, SceneNode& n) { n.castShadow = b; });
    });
    f->addRow(tr("Cast shadow"), m_castShadow);
    f->addRow(tr("Shadow bias"), scalar(m_shadowBias, 0, 0.1, 0.001, 4, [](SceneNode& n, float v) { n.shadowBias = v; }));
    f->addRow(tr("Shadow normal bias"), scalar(m_shadowNormalBias, 0, 0.1, 0.001, 4, [](SceneNode& n, float v) { n.shadowNormalBias = v; }));
    m_kindPages->addWidget(page);
  }
  {
    auto page = new QWidget;
    auto f = new QFormLayout{page};
    f->setContentsMargins(0, 8, 0, 0);
    f->addRow(tr("Field of view"), scalar(m_fov, 1, 170, 1, 1, [](SceneNode& n, float v) { n.fov = v; }));
    f->addRow(tr("Near"), scalar(m_near, 0.001, 10000, 0.05, 3, [](SceneNode& n, float v) { n.nearPlane = v; }));
    f->addRow(tr("Far"), scalar(m_far, 0.01, 1000000, 10, 2, [](SceneNode& n, float v) { n.farPlane = v; }));
    m_active = new QCheckBox;
    connect(m_active, &QCheckBox::toggled, this, [this](bool b) {
      editSelected([&](SceneData& s, SceneNode& n) {
        if(b)
          s.setActiveCamera(n.id);
        else
          n.activeCamera = false;
      });
    });
    f->addRow(tr("Active camera"), m_active);
    auto fromView = new QPushButton{tr("Place where the view is")};
    connect(fromView, &QPushButton::clicked, this, [this] {
      editSelected([&](SceneData& s, SceneNode& n) {
        placeAtView(s, n, m_view->camera());
      });
    });
    f->addRow(fromView);
    m_kindPages->addWidget(page);
  }
  {
    auto page = new QWidget;
    auto f = new QFormLayout{page};
    f->setContentsMargins(0, 8, 0, 0);
    m_assetPath = textField([this](const QString& path) {
      editSelected([&](SceneData&, SceneNode& n) { n.assetPath = path; });
    });
    f->addRow(tr("File"), m_assetPath);
    auto browse = new QPushButton{tr("Choose...")};
    connect(browse, &QPushButton::clicked, this, [this] {
      const auto* n = m_model.scene().find(m_selected);
      if(!n)
        return;
      // The selection can change before the dialog is closed.
      const int32_t id = n->id;
      const QString file = QFileDialog::getOpenFileName(
          this, tr("Asset file"), QFileInfo{assetFile(n->assetPath)}.absolutePath(),
          assetFilter());
      if(!file.isEmpty())
        editNode(id, [&](SceneData&, SceneNode& node) {
          node.assetPath = score::relativizeFilePath(file, m_context);
        });
    });
    auto reload = new QPushButton{tr("Read again")};
    reload->setToolTip(tr("Load the file again after it changed on disk"));
    connect(reload, &QPushButton::clicked, this, [this] {
      if(const auto* n = m_model.scene().find(m_selected))
        AssetCache::instance().reload(assetFile(n->assetPath));
    });
    auto row = new QWidget;
    auto h = new QHBoxLayout{row};
    h->setContentsMargins(0, 0, 0, 0);
    h->addWidget(browse);
    h->addWidget(reload);
    f->addRow(row);
    m_kindPages->addWidget(page);
  }
  {
    auto page = new QWidget;
    auto f = new QFormLayout{page};
    f->setContentsMargins(0, 8, 0, 0);
    m_partPath = textField([this](const QString& path) {
      editSelected([&](SceneData&, SceneNode& n) { n.partPath = path; });
    });
    m_partPath->setPlaceholderText(tr("Name, Group/Name, **/Name..."));
    m_partPath->setToolTip(tr(
        "The nodes of what the Input receives that this moves: their names from the top "
        "down, separated by '/'.\n"
        "'*' stands for any name or part of one, '**' for any number of levels, '?' for "
        "one character.\n"
        "A geometry connected directly is one node without a name: '*' names it.\n"
        "The transform is applied on top of the one the nodes come with; hiding this "
        "hides them."));
    f->addRow(tr("Nodes"), m_partPath);
    m_kindPages->addWidget(page);
  }
  form->addRow(m_kindPages);
  for(auto* combo : m_properties->findChildren<QComboBox*>())
  {
    // The wheel scrolls the panel: it changes what is under it by accident.
    combo->installEventFilter(this);
    combo->setFocusPolicy(Qt::StrongFocus);
  }
  return m_properties;
}

void Editor::refreshProperties()
{
  m_refreshing = true;
  const auto& scene = m_model.scene();
  const auto* n = scene.find(m_selected);
  // Nothing selected: not the last node's values.
  m_properties->setVisible(n != nullptr);
  m_nothing->setVisible(n == nullptr);
  // A value being typed stays, for the node it is typed for.
  if(std::exchange(m_shown, m_selected) != m_selected)
    for(auto& field : m_fields)
      field.first->setModified(false);
  auto setText = [](QLineEdit* t, const QString& text) {
    if(!t->isModified() && t->text() != text)
      t->setText(text);
  };
  auto setValue = [](QDoubleSpinBox* b, float v) {
    if(!static_cast<DragSpinBox*>(b)->text()->isModified())
      b->setValue(v);
  };
  if(n)
  {
    setText(m_name, n->name);
    m_visible->setChecked(n->visible);

    refreshParents(*n);

    for(int i = 0; i < 3; i++)
    {
      setValue(m_position[i], n->position[i]);
      setValue(m_rotation[i], n->rotation[i]);
      setValue(m_scale[i], n->scale[i]);
    }
    m_kindPages->setCurrentIndex(
        n->isPrimitive()                 ? 1
        : n->kind == NodeKind::Light     ? 2
        : n->kind == NodeKind::Camera    ? 3
        : n->kind == NodeKind::Asset     ? 4
        : n->kind == NodeKind::Part      ? 5
                                         : 0);
    setText(m_partPath, n->partPath);
    setText(m_assetPath, n->assetPath);
    setValue(m_metallic, n->metallic);
    setValue(m_roughness, n->roughness);
    setValue(m_emissiveStrength, n->emissiveStrength);
    m_lightKind->setCurrentIndex(int(n->light));
    setValue(m_intensity, n->intensity);
    setValue(m_range, n->range);
    setValue(m_innerCone, n->innerCone);
    setValue(m_outerCone, n->outerCone);
    m_castShadow->setChecked(n->castShadow);
    m_lightDecay->setCurrentIndex(int(n->decay));
    setValue(m_lightWidth, n->lightWidth);
    setValue(m_lightHeight, n->lightHeight);
    setValue(m_lightRadius, n->lightRadius);
    setValue(m_shadowBias, n->shadowBias);
    setValue(m_shadowNormalBias, n->shadowNormalBias);
    setValue(m_fov, n->fov);
    setValue(m_near, n->nearPlane);
    setValue(m_far, n->farPlane);
    m_active->setChecked(n->activeCamera);
    for(auto& [button, get] : m_colorButtons)
    {
      const QVector3D c = get(*n);
      // A swatch as the button's icon: style sheets are not always compiled in.
      QPixmap swatch{64, 14};
      swatch.fill(QColor::fromRgbF(
          std::clamp(c.x(), 0.f, 1.f), std::clamp(c.y(), 0.f, 1.f),
          std::clamp(c.z(), 0.f, 1.f)));
      button->setIcon(swatch);
      button->setIconSize(swatch.size());
    }
  }
  m_refreshing = false;
}
}
