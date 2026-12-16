#pragma once
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>

#include <Threedim/SceneEditor/AssetCache.hpp>
#include <Threedim/SceneEditor/SceneBuilder.hpp>
#include <Threedim/SceneEditor/SceneData.hpp>
#include <Threedim/SceneEditor/Viewport.hpp>

#include <QKeySequence>
#include <QWidget>

#include <functional>
#include <memory>
#include <vector>

class QAction;
class QCloseEvent;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QKeyEvent;
class QLabel;
class QTimer;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
namespace score
{
struct DocumentContext;
}
namespace Gfx::SceneEditor
{
class Model;
class SceneView;
/**
 * The window of the Scene Editor: the list of nodes on the left, the 3D view
 * in the middle, the properties of the selected node on the right, and a bar
 * to add nodes and pick the gizmo. Everything it changes goes through the
 * SetSceneEditorScene command, so every edit can be undone; a drag in the
 * view, or a run of steps in a number box, is one undo step.
 */
class Editor final : public QWidget
{
public:
  Editor(Model& model, const score::DocumentContext& ctx, QWidget* parent);
  ~Editor() override;

private:
  //! A file added to the scene, and where it goes.
  struct AddedFile
  {
    QString path;
    QVector3D at;
    //! Null while it loads.
    std::shared_ptr<const LoadedAsset> asset;
  };

  //! Applies a scene: as part of an ongoing edit (a drag), or at once, as an
  //! undo step of its own.
  void apply(const SceneData& scene, bool ongoing);
  //! Ends the ongoing edit, if there is one: it becomes an undo step.
  void commit();
  //! An edit is applied to the model before it is a command of the document:
  //! meanwhile the document counts as modified, and whatever else changes its
  //! history (an undo from the main window, an edit elsewhere) ends it first.
  void openEdit();
  //! The same as commit(), and nothing else; whether there was one.
  bool closeEdit();
  void editIsOver();
  //! Edits a node, or the selected one, with a function, then applies.
  template <typename F>
  void editNode(int32_t id, F&& f, bool ongoing = false);
  template <typename F>
  void editSelected(F&& f, bool ongoing = false);

  //! A value typed in a field and not entered yet: the field keeps it when
  //! the node changes, and it is for the node the field shows.
  bool isTyping() const;
  //! Enters it.
  void finishTyping();

  void select(int32_t id);
  void refreshTree();
  void refreshProperties();
  void addNode(NodeKind kind);
  void addAssets(const QStringList& files, QVector3D at);
  void duplicateSelected();
  void deleteSelected();
  void copySelected();
  void pasteCopied();
  void groupSelected();
  //! Puts a node under another one (-1: the root), or says why it cannot be.
  void moveUnder(int32_t node, int32_t parent);
  void renameSelected();
  bool canPaste() const;
  void showMenu(QPoint globalPos);
  //! Gives the shaded view the scene as it is now.
  void publish();
  //! The file a path stored in an Asset node names.
  QString assetFile(const QString& stored) { return m_files(stored); }
  //! Makes the nodes of the files that were added and are loaded by now,
  //! each resting on its point; true when it made some.
  bool placeLoaded();
  //! The same without waiting: those that still load have no size yet, and go
  //! where they were dropped.
  void placeAll();
  void place(const std::vector<std::vector<AddedFile>>& drops);
  void closeEvent(QCloseEvent*) override;
  bool eventFilter(QObject* watched, QEvent* event) override;
  bool event(QEvent* event) override;
  //! What a key of the whole editor does, or null when it is not one.
  const std::function<void()>* keyAction(const QKeyEvent& event) const;
  QWidget* makeProperties();
  QPushButton* colorButton(std::function<QVector3D(const SceneNode&)> get,
                           std::function<void(SceneNode&, QVector3D)> set);

  Model& m_model;
  //! The keys of the whole editor.
  std::vector<std::pair<QKeySequence, std::function<void()>>> m_keys;
  OngoingCommandDispatcher m_dispatcher;
  //! An edit is ongoing.
  bool m_pending{false};
  QMetaObject::Connection m_aboutToChange;
  //! Set while the widgets are being filled from the model: their change
  //! signals must not come back as edits.
  bool m_refreshing{false};
  int32_t m_selected{-1};
  //! The node the fields were last filled from.
  int32_t m_shown{-1};

  Viewport* m_view{};
  //! Draws the picture of the view: the scene through the Geometry viewer's
  //! renderer.
  std::unique_ptr<SceneView> m_sceneView;
  //! Repaints the view while the score plays.
  QTimer* m_liveTimer{};
  //! The process was playing when it last looked.
  bool m_liveRunning{false};
  SceneBuilder m_builder;
  //! Files added to the scene and still loading, one list per drop. Their
  //! nodes are made once the files of one drop are all loaded and their size
  //! is known: adding them is then one edit, and one undo step.
  std::vector<std::vector<AddedFile>> m_adding;
  QComboBox* m_shading{};
  QCheckBox* m_scaleLink{};
  QTreeWidget* m_tree{};
  QPushButton* m_modeButtons[4]{};
  QPushButton* m_axesButton{};
  QToolButton* m_addButton{};
  const score::DocumentContext& m_context;
  AssetPaths m_files;
  //! What the tree was last built from: it is rebuilt only when this changes.
  struct Row
  {
    int32_t id, parent;
    NodeKind kind;
    bool visible;
    QString name;
  };
  std::vector<Row> m_rows;
  //! Counts the times it was, and the node and the count the list of parents
  //! was made for.
  int m_treeVersion{};
  std::pair<int32_t, int> m_parentsOf{-1, -1};
  //! The row of a node, or null.
  QTreeWidgetItem* rowOf(int32_t id) const;
  void refreshParents(const SceneNode& node);

  QWidget* m_properties{};
  //! In their place when nothing is selected.
  QLabel* m_nothing{};
  QLineEdit* m_name{};
  QCheckBox* m_visible{};
  QComboBox* m_parent{};
  QDoubleSpinBox* m_position[3]{};
  QDoubleSpinBox* m_rotation[3]{};
  QDoubleSpinBox* m_scale[3]{};
  QStackedWidget* m_kindPages{};
  // Material
  QPushButton* m_color{};
  QDoubleSpinBox* m_metallic{};
  QDoubleSpinBox* m_roughness{};
  QPushButton* m_emissive{};
  QDoubleSpinBox* m_emissiveStrength{};
  // Light
  QComboBox* m_lightKind{};
  QPushButton* m_lightColor{};
  QDoubleSpinBox* m_intensity{};
  QDoubleSpinBox* m_range{};
  QDoubleSpinBox* m_innerCone{};
  QDoubleSpinBox* m_outerCone{};
  QCheckBox* m_castShadow{};
  QComboBox* m_lightDecay{};
  QDoubleSpinBox* m_lightWidth{};
  QDoubleSpinBox* m_lightHeight{};
  QDoubleSpinBox* m_lightRadius{};
  QDoubleSpinBox* m_shadowBias{};
  QDoubleSpinBox* m_shadowNormalBias{};
  // Camera
  QDoubleSpinBox* m_fov{};
  QDoubleSpinBox* m_near{};
  QDoubleSpinBox* m_far{};
  QCheckBox* m_active{};
  // Asset
  QLineEdit* m_assetPath{};
  QLineEdit* m_partPath{};
  QAction* m_addPart{};
  std::vector<std::pair<QPushButton*, std::function<QVector3D(const SceneNode&)>>> m_colorButtons;
  //! Every field that is typed in, with its number box when it is in one.
  std::vector<std::pair<QLineEdit*, QDoubleSpinBox*>> m_fields;
};
}
