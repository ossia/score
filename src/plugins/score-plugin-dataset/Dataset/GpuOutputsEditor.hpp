#pragma once
#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <QWidget>

#include <Dataset/GpuOutputs.hpp>

#include <score_plugin_dataset_export.h>

#include <vector>

class QComboBox;
class QPlainTextEdit;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QFormLayout;
namespace score
{
struct DocumentContext;
}
namespace Dataset
{
class ProcessModel;

/**
 * @brief The GPU outputs of a Dataset: buffers and geometries, each made of
 * fields whose components are columns.
 *
 * Above, the outputs, an outlet each: added, duplicated, removed. Below, the
 * one chosen: its name, its packing (std430, std140, tight, a stride of one's
 * own), its primitive for a geometry, its rows; then its fields as a grid:
 * a row per field, a column per number of the table (a float of a wide
 * column, the time, the index). A cell holds the position the column has in
 * the field: a click adds it last or takes it out, a number typed in it moves
 * it there. Then the layout as a shader reads it, and for a buffer the GLSL
 * struct to paste.
 *
 * Every gesture is one undo step. Object names for the tests: "gpuOutputList",
 * "gpuAddBuffer", "gpuAddGeometry", "gpuDuplicate", "gpuRemove", "gpuName",
 * "gpuPacking", "gpuStride", "gpuPrimitive", "gpuExtent", "gpuWindow",
 * "gpuFields", "gpuAddField", "gpuRemoveField", "gpuLayout"; in the grid,
 * the widgets of field i "gpuSemantic<i>", "gpuType<i>", "gpuBinding<i>".
 */
class SCORE_PLUGIN_DATASET_EXPORT GpuOutputsEditor final : public QWidget
{
public:
  //! Columns of the grid before those of the table
  enum Column : int
  {
    NameColumn,
    SemanticColumn,
    TypeColumn,
    BindingColumn,
    FirstSourceColumn
  };

  GpuOutputsEditor(
      const ProcessModel& proc, const score::DocumentContext& ctx, QWidget* parent);
  ~GpuOutputsEditor() override;

  //! The key of the output shown; -1: none
  int currentKey() const noexcept { return m_currentKey; }
  void setCurrentKey(int key);

  //! What a column of the grid's sources is: the time, the index, or a float
  //! of a column
  const std::vector<GpuSource>& gridSources() const noexcept { return m_sources; }

  //! A click on the cell of field @p row and grid column @p column
  void toggle(int row, int column);
  //! A position typed in a cell: 1 is first; 0 takes the column out
  void moveTo(int row, int column, int position);

private:
  const GpuOutput* current() const;
  void submit(GpuOutputs outs);
  //! The outputs with the one shown changed by @p f
  template <typename F>
  void edit(F&& f);

  void updateList();
  void updateOutput();
  void updateSources();
  void updateGrid();
  //! The index of @p s in a field's sources that is grid column @p column
  int sourceAt(const GpuField& f, int column) const;

  const ProcessModel& m_process;
  const score::DocumentContext& m_ctx;
  CommandDispatcher<> m_disp;
  int m_currentKey{-1};
  std::vector<GpuSource> m_sources;
  bool m_updating{};

  QListWidget* m_list{};
  QPushButton* m_addBuffer{};
  QPushButton* m_addGeometry{};
  QPushButton* m_duplicate{};
  QPushButton* m_remove{};
  QWidget* m_details{};
  QFormLayout* m_form{};
  QLineEdit* m_name{};
  QComboBox* m_packing{};
  QSpinBox* m_stride{};
  QComboBox* m_primitive{};
  QComboBox* m_extent{};
  QSpinBox* m_window{};
  QTableWidget* m_grid{};
  QPushButton* m_addField{};
  QPushButton* m_removeField{};
  QPlainTextEdit* m_layout{};
};
}
