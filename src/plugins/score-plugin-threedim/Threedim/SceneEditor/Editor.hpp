#pragma once
#include <score/command/Dispatchers/OngoingCommandDispatcher.hpp>

#include <Threedim/SceneEditor/SceneBuilder.hpp>
#include <Threedim/SceneEditor/SceneData.hpp>
#include <Threedim/SceneEditor/Viewport.hpp>

#include <map>
#include <memory>

#include <QWidget>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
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
  //! Rests the files just added on the point they were dropped at, once
  //! they are loaded and their size is known.
  bool placeLoaded(SceneData& scene);
  bool eventFilter(QObject* watched, QEvent* event) override;
  QWidget* makeProperties();
  QPushButton* colorButton(std::function<QVector3D(const SceneNode&)> get,
                           std::function<void(SceneNode&, QVector3D)> set);

  Model& m_model;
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
  SceneBuilder m_builder;
  //! Asset nodes waiting for their file to load, and where they were dropped.
  std::map<int32_t, QVector3D> m_placing;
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
  // Camera
  QDoubleSpinBox* m_fov{};
  QDoubleSpinBox* m_near{};
  QDoubleSpinBox* m_far{};
  QCheckBox* m_active{};
  // Asset
  QLineEdit* m_assetPath{};
  std::vector<std::pair<QPushButton*, std::function<QVector3D(const SceneNode&)>>> m_colorButtons;
};
}
