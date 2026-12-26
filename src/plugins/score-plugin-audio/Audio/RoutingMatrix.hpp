#pragma once
#include <Audio/AudioBus.hpp>

#include <QString>
#include <QWidget>

#include <score_plugin_audio_export.h>

#include <functional>
#include <memory>
#include <vector>

class QLabel;
class QLineEdit;
class QModelIndex;
class QTableView;
class QToolButton;
namespace Audio
{
struct RoutingState;
class RoutingGrid;
class RoutingBusTable;

/**
 * Buses against the channels of the sound card: the inputs each takes on the
 * left of its name, the outputs it is sent to on the right. A bus is a row,
 * which unfolds to route its channels one by one. The channels of a card that
 * has many of them, up to 1024 and more, are folded by groups.
 */
class SCORE_PLUGIN_AUDIO_TEST_EXPORT RoutingMatrix final : public QWidget
{
public:
  enum class Direction
  {
    FromCard,
    ToCard
  };

  struct Bus
  {
    //! Its path in the device. Only the last part is edited.
    QString name;
    BusSettings settings;
    //! Neither renamed nor removed.
    bool permanent{};
  };

  explicit RoutingMatrix(QWidget* parent = nullptr);
  ~RoutingMatrix() override;

  void setCardChannels(int inputs, int outputs);
  int cardChannels(Direction d) const noexcept;
  //! How many of them the engine has open. The others can be routed, and are dimmed.
  void setOpenChannels(int inputs, int outputs);

  void setBuses(std::vector<Bus> buses);
  const std::vector<Bus>& buses() const noexcept;

  int currentBus() const;
  void setCurrentBus(int bus);
  void editName(int bus);
  void setUnfolded(int bus, bool b);
  //! With a card of many channels, they are folded by groups: opens or closes
  //! the group that a column is in.
  void setFoldOpen(Direction d, int column, bool open);
  //! Scrolls to the first channels of the card that a bus is routed to.
  void showRoutes(int bus);
  //! Unfolds the group of a channel of the card and scrolls to it, on the row
  //! of the current bus.
  void showChannel(Direction d, int channel);

  //! What a click does. The row of a bus routes it whole, from its first
  //! channel on that one and the next ones after it, or takes the routes of that
  //! side away if it starts there. The row of a channel routes that one.
  void click(Direction d, int row, int cardChannel);
  //! Takes away the routes of a row on that side.
  void clear(Direction d, int row);

  //! Asked for the changes of a gesture. They apply here when it is not set.
  std::function<void(int bus, const BusSettings&)> onChange;
  std::function<void(int bus, const QString& name)> onRename;
  //! Why a bus cannot have this name: empty when it can.
  std::function<QString(int bus, const QString& name)> nameProblem;
  std::function<void()> onAdd;
  std::function<void(int bus)> onRemove;

  QTableView* grid(Direction d) const noexcept;

  QSize sizeHint() const override;

protected:
  void showEvent(QShowEvent* e) override;
  void resizeEvent(QResizeEvent* e) override;

private:
  friend class RoutingGrid;
  friend class RoutingBusTable;
  void change(int bus, const BusSettings& s);
  void rename(int bus, const QString& name);
  void removeCurrent();
  //! The bus of a row that stands for a whole one, not for one of its channels.
  int removableBus(const QModelIndex& idx) const;
  void remove(int bus);
  void setHovered(Direction d, const QModelIndex& idx);
  void rebuild();
  void rebuildGrids();
  void updateLayout();
  void updateButtons();

  std::unique_ptr<RoutingState> m_state;
  RoutingGrid* m_grids[2]{};
  RoutingBusTable* m_table{};
  QLabel* m_titles[2]{};
  QLineEdit* m_finds[2]{};
  QToolButton* m_add{};
  QToolButton* m_remove{};
};
}
