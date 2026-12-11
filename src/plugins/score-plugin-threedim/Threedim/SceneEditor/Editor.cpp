#include "Editor.hpp"

#include <score/document/DocumentContext.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/Document.hpp>

#include <Threedim/SceneEditor/AssetCache.hpp>
#include <Threedim/SceneEditor/Commands.hpp>
#include <Threedim/SceneEditor/Process.hpp>

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QKeyEvent>
#include <QShortcut>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace Gfx::SceneEditor
{
Editor::Editor(Model& model, const score::DocumentContext& ctx, QWidget* parent)
    : QWidget{parent}
    , m_model{model}
    , m_dispatcher{ctx.commandStack}
    , m_context{ctx}
{
  setWindowTitle(tr("Scene Editor"));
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
    const QStringList files = QFileDialog::getOpenFileNames(
        this, tr("Add assets"), {},
        tr("3D files (*.obj *.gltf *.glb *.fbx *.ply *.stl *.off *.usd *.usda *.usdc "
           "*.usdz *.vdb *.nvdb *.splat *.spz);;All files (*)"));
    if(!files.isEmpty())
      addAssets(files, m_view->groundPoint(m_view->rect().center()));
  });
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
    auto b = new QToolButton;
    b->setText(tr(modeNames[i]));
    b->setToolTip(tr(modeTips[i]));
    b->setCheckable(true);
    b->setAutoExclusive(true);
    b->setChecked(i == 0);
    connect(b, &QToolButton::clicked, this, [this, i] { m_view->setMode(GizmoMode(i)); });
    m_modeButtons[i] = b;
    bar->addWidget(b);
  }
  m_axesButton = new QToolButton;
  m_axesButton->setText(tr("Own axes"));
  m_axesButton->setToolTip(
      tr("Move and rotate along the node's own axes instead of the world's (X)"));
  m_axesButton->setCheckable(true);
  connect(m_axesButton, &QToolButton::toggled, this, [this](bool b) {
    m_view->setLocalAxes(b);
  });
  bar->addWidget(m_axesButton);
  bar->addSpacing(12);
  auto frame = new QToolButton;
  frame->setText(tr("Frame"));
  connect(frame, &QToolButton::clicked, this, [this] { m_view->frame(); });
  bar->addWidget(frame);
  auto dup = new QToolButton;
  dup->setText(tr("Duplicate"));
  auto doDuplicate = [this] { duplicateSelected(); };
  connect(dup, &QToolButton::clicked, this, doDuplicate);
  bar->addWidget(dup);
  auto del = new QToolButton;
  del->setText(tr("Delete"));
  auto doDelete = [this] { deleteSelected(); };
  connect(del, &QToolButton::clicked, this, doDelete);
  bar->addWidget(del);
  bar->addStretch(1);
  bar->addWidget(new QLabel{tr("View angle")});
  auto fov = new QDoubleSpinBox;
  fov->setRange(10, 120);
  fov->setDecimals(0);
  fov->setSingleStep(5);
  fov->setSuffix(QStringLiteral("°"));
  fov->setToolTip(tr("Field of view of this editing view (not of the scene's cameras)"));
  bar->addWidget(fov);
  lay->addLayout(bar);

  auto split = new QSplitter{Qt::Horizontal};
  m_tree = new QTreeWidget;
  m_tree->setHeaderHidden(true);
  m_tree->setMinimumWidth(110);
  connect(m_tree, &QTreeWidget::currentItemChanged, this,
          [this](QTreeWidgetItem* it, QTreeWidgetItem*) {
    if(m_refreshing)
      return;
    select(it ? it->data(0, Qt::UserRole).toInt() : -1);
  });
  split->addWidget(m_tree);

  m_view = new Viewport;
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
      m_pending = false;
      m_dispatcher.rollback();
    }
  };
  m_view->onFilesDropped = [this](const QStringList& files, QVector3D at) {
    addAssets(files, at);
  };
  fov->setValue(m_view->camera().fov);
  connect(fov, &QDoubleSpinBox::valueChanged, this, [this](double v) {
    m_view->setViewFov(float(v));
  });
  split->addWidget(m_view);

  auto scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setMinimumWidth(200);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setWidget(makeProperties());
  split->addWidget(scroll);
  split->setStretchFactor(0, 0);
  split->setStretchFactor(1, 1);
  split->setStretchFactor(2, 0);
  // The view takes what the two side panels leave, also when the editor is a
  // tab of the main window rather than a window of its own.
  split->setSizes({170, 100000, 270});
  lay->addWidget(split, 1);

  // Undo, redo, or another view of the same process: follow the model.
  connect(&m_model, &Model::sceneChanged, this, [this] {
    m_view->setScene(m_model.scene());
    if(!m_model.scene().find(m_selected))
      m_selected = -1;
    refreshTree();
    refreshProperties();
  });

  // Keys of the whole editor. Text being typed in a field keeps its own keys:
  // a field claims them before a shortcut sees them.
  auto key = [this](QKeySequence seq, auto&& f) {
    auto sc = new QShortcut{seq, this};
    sc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(sc, &QShortcut::activated, this, std::forward<decltype(f)>(f));
  };
  key(QKeySequence::Copy, [this] { copySelected(); });
  key(QKeySequence::Cut, [this] {
    copySelected();
    deleteSelected();
  });
  key(QKeySequence::Paste, [this] { pasteCopied(); });
  key(Qt::CTRL | Qt::Key_D, [this] { duplicateSelected(); });
  key(Qt::CTRL | Qt::Key_G, [this] { groupSelected(); });
  key(Qt::Key_F2, [this] {
    if(m_model.scene().find(m_selected))
    {
      m_name->setFocus();
      m_name->selectAll();
    }
  });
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
  // The node list answers the view's keys (W, E, R, F, H, Delete...).
  m_tree->installEventFilter(this);
  for(auto* b : {add, frame, dup, del})
    b->setFocusPolicy(Qt::NoFocus);
  add->setToolTip(tr("Add a node (Shift+A)"));
  frame->setToolTip(tr("Frame the selection (F); everything: A"));
  dup->setToolTip(tr("Duplicate (Ctrl+D)"));
  del->setToolTip(tr("Delete (Del)"));

  m_view->setScene(m_model.scene());
  m_view->frame();
  refreshTree();
  refreshProperties();
  resize(1180, 680);
}

Editor::~Editor()
{
  commit();
}

void Editor::apply(const SceneData& scene, bool ongoing)
{
  m_dispatcher.submit<SetSceneEditorScene>(m_model, scene);
  m_pending = true;
  if(!ongoing)
    commit();
}

void Editor::commit()
{
  if(!m_pending)
    return;
  m_pending = false;
  m_dispatcher.commit();
}

template <typename F>
void Editor::editSelected(F&& f, bool ongoing)
{
  if(m_refreshing)
    return;
  SceneData s = m_model.scene();
  auto* n = s.find(m_selected);
  if(!n)
    return;
  f(s, *n);
  apply(s, ongoing);
}

void Editor::select(int32_t id)
{
  // What was being typed for the previous node is its own undo step.
  commit();
  m_selected = m_model.scene().find(id) ? id : -1;
  m_view->setSelected(m_selected);
  // The row of the tree, without the tree telling us back.
  m_refreshing = true;
  QTreeWidgetItem* found{};
  for(QTreeWidgetItemIterator it{m_tree}; *it; ++it)
    if((*it)->data(0, Qt::UserRole).toInt() == m_selected)
      found = *it;
  m_tree->setCurrentItem(found);
  m_refreshing = false;
  refreshProperties();
}

void Editor::addNode(NodeKind kind)
{
  SceneData s = m_model.scene();
  // Under the selected group, else at the root.
  const auto* sel = s.find(m_selected);
  const int32_t id = s.add(kind, sel && sel->kind == NodeKind::Empty ? sel->id : -1);
  auto* n = s.find(id);
  if(kind == NodeKind::Camera)
  {
    // A new camera sees what the editing view sees.
    n->position = m_view->camera().eye();
    n->rotation = m_view->camera().eulerRotation();
    n->fov = m_view->camera().fov;
  }
  else if(n->parent == -1)
  {
    // Where the view is looking, on the ground for a shape, above it for a light.
    n->position = m_view->camera().target;
    n->position.setY(n->isPrimitive() && kind != NodeKind::Plane ? 0.5f : kind == NodeKind::Light ? 3.f : 0.f);
  }
  apply(s, false);
  select(id);
}

namespace
{
//! What Ctrl+C keeps: shared by every Scene Editor of the application.
std::vector<SceneNode>& copiedNodes()
{
  static std::vector<SceneNode> nodes;
  return nodes;
}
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
  if(m_model.scene().find(m_selected))
    copiedNodes() = m_model.scene().subtree(m_selected);
}

void Editor::pasteCopied()
{
  if(copiedNodes().empty())
    return;
  SceneData s = m_model.scene();
  // Next to what is selected: under the same parent, or in a selected group.
  int32_t parent = -1;
  if(const auto* sel = s.find(m_selected))
    parent = sel->kind == NodeKind::Empty ? sel->id : sel->parent;
  const int32_t id = s.paste(copiedNodes(), parent);
  if(id < 0)
    return;
  s.find(id)->position += QVector3D{0.5f, 0.f, 0.5f};
  apply(s, false);
  select(id);
}

void Editor::groupSelected()
{
  SceneData s = m_model.scene();
  const auto* sel = s.find(m_selected);
  if(!sel)
    return;
  // A group where the node is, with the node in it, unmoved.
  const int32_t node = sel->id, parent = sel->parent;
  const QVector3D at = sel->position;
  const int32_t group = s.add(NodeKind::Empty, parent);
  s.find(group)->position = at;
  s.reparent(node, group);
  apply(s, false);
  select(group);
}

bool Editor::eventFilter(QObject* watched, QEvent* event)
{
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
  return QWidget::eventFilter(watched, event);
}

void Editor::addAssets(const QStringList& files, QVector3D at)
{
  if(files.isEmpty())
    return;
  SceneData s = m_model.scene();
  int32_t last = -1;
  QVector3D pos = at;
  for(const QString& file : files)
  {
    last = s.add(NodeKind::Asset);
    auto* n = s.find(last);
    n->assetPath = file;
    n->position = pos;
    // The file's name, kept free among the nodes.
    const QString base = QFileInfo{file}.completeBaseName();
    if(!base.isEmpty())
    {
      QString name = base;
      for(int k = 2; k < 10000; k++)
      {
        bool taken = false;
        for(const auto& o : s.nodes)
          taken = taken || (o.id != last && o.name == name);
        if(!taken)
          break;
        name = QStringLiteral("%1 %2").arg(base).arg(k);
      }
      n->name = name;
    }
    // Several files: side by side rather than one in another.
    pos += QVector3D{1.5f, 0.f, 0.f};
    AssetCache::instance().get(file);
  }
  apply(s, false);
  select(last);
}

void Editor::refreshTree()
{
  // Dragging a node changes numbers, not the tree: leave the tree alone then.
  QString signature;
  for(const auto& n : m_model.scene().nodes)
    signature += QStringLiteral("%1|%2|%3|%4|%5;")
                     .arg(n.id)
                     .arg(n.parent)
                     .arg(int(n.kind))
                     .arg(int(n.visible))
                     .arg(n.name);
  if(signature == m_treeSignature && m_tree->topLevelItemCount() > 0)
  {
    QTreeWidgetItem* found{};
    for(QTreeWidgetItemIterator it{m_tree}; *it; ++it)
      if((*it)->data(0, Qt::UserRole).toInt() == m_selected)
        found = *it;
    if(found != m_tree->currentItem())
    {
      m_refreshing = true;
      m_tree->setCurrentItem(found);
      m_refreshing = false;
    }
    return;
  }
  m_treeSignature = signature;

  m_refreshing = true;
  m_tree->clear();
  const auto& scene = m_model.scene();
  std::function<void(QTreeWidgetItem*, int32_t)> fill
      = [&](QTreeWidgetItem* parentItem, int32_t parent) {
    for(const auto& n : scene.nodes)
    {
      // Nodes whose parent is missing are shown at the root.
      const bool here = n.parent == parent || (parent == -1 && n.parent != -1 && !scene.find(n.parent));
      if(!here)
        continue;
      auto item = parentItem ? new QTreeWidgetItem{parentItem} : new QTreeWidgetItem{m_tree};
      item->setText(0, QStringLiteral("%1  (%2)").arg(n.name, kindName(n.kind)));
      item->setData(0, Qt::UserRole, n.id);
      if(!n.visible)
        item->setForeground(0, QColor(140, 140, 140));
      if(n.id == m_selected)
        m_tree->setCurrentItem(item);
      fill(item, n.id);
    }
  };
  fill(nullptr, -1);
  m_tree->expandAll();
  m_refreshing = false;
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
    const QVector3D c = get(*n);
    const QColor picked = QColorDialog::getColor(
        QColor::fromRgbF(
            std::clamp(c.x(), 0.f, 1.f), std::clamp(c.y(), 0.f, 1.f), std::clamp(c.z(), 0.f, 1.f)),
        this);
    if(!picked.isValid())
      return;
    editSelected([&](SceneData&, SceneNode& node) {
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
    auto s = new QDoubleSpinBox;
    s->setRange(lo, hi);
    s->setSingleStep(step);
    s->setDecimals(decimals);
    s->setKeyboardTracking(false);
    // Three of them share a row of a narrow panel: the range, not the box,
    // decides how many digits there can be.
    s->setMinimumWidth(52);
    s->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    // A run of steps in one box is one undo step, closed when the box is left.
    connect(s, &QDoubleSpinBox::editingFinished, this, [this] { commit(); });
    return s;
  };
  auto row3 = [&](QDoubleSpinBox* boxes[3], double lo, double hi, double step, int dec,
                  std::function<void(SceneNode&, int, float)> set) {
    auto w = new QWidget;
    auto h = new QHBoxLayout{w};
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(2);
    for(int i = 0; i < 3; i++)
    {
      boxes[i] = spin(lo, hi, step, dec);
      connect(boxes[i], &QDoubleSpinBox::valueChanged, this, [this, i, set](double v) {
        editSelected([&](SceneData&, SceneNode& n) { set(n, i, float(v)); }, true);
      });
      h->addWidget(boxes[i]);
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

  m_name = new QLineEdit;
  connect(m_name, &QLineEdit::editingFinished, this, [this] {
    const QString name = m_name->text().trimmed();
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
    const int32_t parent = m_parent->itemData(i).toInt();
    editSelected([&](SceneData& s, SceneNode& n) { s.reparent(n.id, parent); });
  });
  form->addRow(tr("Parent"), m_parent);

  form->addRow(tr("Position"), row3(m_position, -100000, 100000, 0.1, 3,
                                    [](SceneNode& n, int i, float v) { n.position[i] = v; }));
  form->addRow(tr("Rotation"), row3(m_rotation, -360, 360, 5, 2,
                                    [](SceneNode& n, int i, float v) { n.rotation[i] = v; }));
  form->addRow(tr("Scale"), row3(m_scale, 0.001, 100000, 0.1, 3,
                                 [](SceneNode& n, int i, float v) { n.scale[i] = v; }));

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
    m_lightKind->addItems({tr("Directional"), tr("Point"), tr("Spot")});
    connect(m_lightKind, &QComboBox::activated, this, [this](int i) {
      editSelected([&](SceneData&, SceneNode& n) { n.light = LightKind(i); });
    });
    f->addRow(tr("Type"), m_lightKind);
    m_lightColor = colorButton(
        [](const SceneNode& n) { return n.lightColor; },
        [](SceneNode& n, QVector3D c) { n.lightColor = c; });
    f->addRow(tr("Colour"), m_lightColor);
    f->addRow(tr("Intensity"), scalar(m_intensity, 0, 1000000, 1, 2, [](SceneNode& n, float v) { n.intensity = v; }));
    f->addRow(tr("Range (0: none)"), scalar(m_range, 0, 100000, 1, 2, [](SceneNode& n, float v) { n.range = v; }));
    f->addRow(tr("Inner cone"), scalar(m_innerCone, 0, 89, 1, 1, [](SceneNode& n, float v) { n.innerCone = v; }));
    f->addRow(tr("Outer cone"), scalar(m_outerCone, 0, 89, 1, 1, [](SceneNode& n, float v) { n.outerCone = v; }));
    m_castShadow = new QCheckBox;
    connect(m_castShadow, &QCheckBox::toggled, this, [this](bool b) {
      editSelected([&](SceneData&, SceneNode& n) { n.castShadow = b; });
    });
    f->addRow(tr("Shadows"), m_castShadow);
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
        // The view is in world space: through the parent's inverse.
        const QMatrix4x4 inv = s.parentWorldMatrix(n.id).inverted();
        n.position = inv.map(m_view->camera().eye());
        n.rotation = (QQuaternion::fromRotationMatrix(inv.normalMatrix().transposed())
                      * QQuaternion::fromEulerAngles(m_view->camera().eulerRotation()))
                         .toEulerAngles();
      });
    });
    f->addRow(fromView);
    m_kindPages->addWidget(page);
  }
  {
    auto page = new QWidget;
    auto f = new QFormLayout{page};
    f->setContentsMargins(0, 8, 0, 0);
    m_assetPath = new QLineEdit;
    connect(m_assetPath, &QLineEdit::editingFinished, this, [this] {
      const QString path = m_assetPath->text().trimmed();
      editSelected([&](SceneData&, SceneNode& n) { n.assetPath = path; });
    });
    f->addRow(tr("File"), m_assetPath);
    auto browse = new QPushButton{tr("Choose...")};
    connect(browse, &QPushButton::clicked, this, [this] {
      const auto* n = m_model.scene().find(m_selected);
      const QString file = QFileDialog::getOpenFileName(
          this, tr("Asset file"), n ? QFileInfo{n->assetPath}.absolutePath() : QString{});
      if(!file.isEmpty())
        editSelected([&](SceneData&, SceneNode& node) { node.assetPath = file; });
    });
    auto reload = new QPushButton{tr("Read again")};
    reload->setToolTip(tr("Load the file again after it changed on disk"));
    connect(reload, &QPushButton::clicked, this, [this] {
      if(const auto* n = m_model.scene().find(m_selected))
        AssetCache::instance().reload(n->assetPath);
    });
    auto row = new QWidget;
    auto h = new QHBoxLayout{row};
    h->setContentsMargins(0, 0, 0, 0);
    h->addWidget(browse);
    h->addWidget(reload);
    f->addRow(row);
    m_kindPages->addWidget(page);
  }
  form->addRow(m_kindPages);
  return m_properties;
}

void Editor::refreshProperties()
{
  m_refreshing = true;
  const auto& scene = m_model.scene();
  const auto* n = scene.find(m_selected);
  m_properties->setEnabled(n != nullptr);
  if(!n)
  {
    // Nothing selected: not the last node's values, greyed.
    m_name->clear();
    m_parent->clear();
    m_kindPages->setCurrentIndex(0);
  }
  if(n)
  {
    // Not while the user types in it.
    if(!m_name->hasFocus())
      m_name->setText(n->name);
    m_visible->setChecked(n->visible);

    m_parent->clear();
    m_parent->addItem(tr("(none)"), -1);
    for(const auto& o : scene.nodes)
    {
      // Not itself, nor anything under it.
      bool under = false;
      int guard = 0;
      for(auto* a = &o; a && guard < 256; a = scene.find(a->parent), guard++)
        under = under || a->id == n->id;
      if(!under)
        m_parent->addItem(o.name, o.id);
    }
    m_parent->setCurrentIndex(std::max(0, m_parent->findData(n->parent)));

    for(int i = 0; i < 3; i++)
    {
      if(!m_position[i]->hasFocus()) m_position[i]->setValue(n->position[i]);
      if(!m_rotation[i]->hasFocus()) m_rotation[i]->setValue(n->rotation[i]);
      if(!m_scale[i]->hasFocus()) m_scale[i]->setValue(n->scale[i]);
    }
    m_kindPages->setCurrentIndex(
        n->isPrimitive()                 ? 1
        : n->kind == NodeKind::Light     ? 2
        : n->kind == NodeKind::Camera    ? 3
        : n->kind == NodeKind::Asset     ? 4
                                         : 0);
    if(!m_assetPath->hasFocus())
      m_assetPath->setText(n->assetPath);
    auto setIf = [](QDoubleSpinBox* b, float v) { if(!b->hasFocus()) b->setValue(v); };
    setIf(m_metallic, n->metallic);
    setIf(m_roughness, n->roughness);
    setIf(m_emissiveStrength, n->emissiveStrength);
    m_lightKind->setCurrentIndex(int(n->light));
    setIf(m_intensity, n->intensity);
    setIf(m_range, n->range);
    setIf(m_innerCone, n->innerCone);
    setIf(m_outerCone, n->outerCone);
    m_castShadow->setChecked(n->castShadow);
    setIf(m_fov, n->fov);
    setIf(m_near, n->nearPlane);
    setIf(m_far, n->farPlane);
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
