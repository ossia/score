#pragma once
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>

#include <Threedim/SceneEditor/SceneBuilder.hpp>
#include <Threedim/SceneEditor/SceneData.hpp>
#include <Threedim/SceneEditor/Viewport.hpp>

#include <map>
#include <memory>

#include <QKeySequence>
#include <QWidget>

#include <functional>
#include <vector>

class QAction;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QKeyEvent;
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
  //! Applies a scene: as part of an ongoing edit (a drag), or at once.
  void apply(const SceneData& scene, bool ongoing);
  void commit();
  //! Edits the selected node with a function, then applies.
  template <typename F>
  void editSelected(F&& f, bool ongoing = false);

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
  void renameSelected();
  bool canPaste() const;
  void showMenu(QPoint globalPos);
  //! Gives the shaded view the scene as it is now.
  void publish();
  //! The file a path stored in an Asset node names: paths are kept relative
  //! to the document when the file is in its folder.
  QString assetFile(const QString& stored) const;
  //! Makes the nodes of the files that were added and are loaded by now,
  //! each resting on its point; true when it made some.
  bool placeLoaded();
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
  bool m_pending{false};
  //! Set while the widgets are being filled from the model: their change
  //! signals must not come back as edits.
  bool m_refreshing{false};
  int32_t m_selected{-1};

  Viewport* m_view{};
  //! Draws the picture of the view: the scene through the Geometry viewer's
  //! renderer.
  std::unique_ptr<SceneView> m_sceneView;
  //! Repaints the view while the score plays.
  QTimer* m_liveTimer{};
  SceneBuilder m_builder;
  //! Files added to the scene and still loading, and where each goes. Their
  //! nodes are made once the files of one drop are all loaded and their size
  //! is known: adding them is then one edit, and one undo step.
  struct AddedFile
  {
    QString path;
    QVector3D at;
  };
  std::vector<std::vector<AddedFile>> m_adding;
  QComboBox* m_shading{};
  QCheckBox* m_scaleLink{};
  QTreeWidget* m_tree{};
  QToolButton* m_modeButtons[4]{};
  QToolButton* m_axesButton{};
  QToolButton* m_addButton{};
  const score::DocumentContext& m_context;
  //! What the tree was last built from: it is rebuilt only when this changes.
  QString m_treeSignature;

  QWidget* m_properties{};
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
};
}
