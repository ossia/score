#pragma once
#include <Process/Scene/Scene.hpp>

#include <QAbstractTableModel>

#include <score_plugin_scenario_export.h>

namespace score
{
struct DocumentContext;
}
namespace Scenario
{
class IntervalModel;

//! The addresses and values a scene sends when it starts. States, controls and
//! processes can be dropped on it.
class SCORE_PLUGIN_SCENARIO_TEST_EXPORT SceneMessagesModel final
    : public QAbstractTableModel
{
public:
  SceneMessagesModel(
      const IntervalModel& interval, const score::DocumentContext& ctx, QObject* parent);

  void setScene(std::optional<Id<Process::Scene>> scene);
  const std::optional<Id<Process::Scene>>& scene() const noexcept { return m_scene; }
  void refresh();
  void remove(std::vector<int> rows);

  int rowCount(const QModelIndex& parent = {}) const override;
  int columnCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
  QVariant headerData(int section, Qt::Orientation o, int role) const override;
  bool setData(const QModelIndex& index, const QVariant& value, int role) override;
  Qt::ItemFlags flags(const QModelIndex& index) const override;
  Qt::DropActions supportedDropActions() const override;
  QStringList mimeTypes() const override;
  bool canDropMimeData(
      const QMimeData* mime, Qt::DropAction action, int row, int column,
      const QModelIndex& parent) const override;
  bool dropMimeData(
      const QMimeData* mime, Qt::DropAction action, int row, int column,
      const QModelIndex& parent) override;

private:
  const IntervalModel& m_interval;
  const score::DocumentContext& m_ctx;
  std::optional<Id<Process::Scene>> m_scene;
  State::MessageList m_messages;
};
}
