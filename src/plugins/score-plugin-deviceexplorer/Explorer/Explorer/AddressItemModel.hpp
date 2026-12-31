#pragma once
#include <State/Widgets/Values/TypeComboBox.hpp>

#include <Explorer/Explorer/ValueEditors.hpp>

#include <Device/Address/AddressSettings.hpp>

#include <Explorer/Explorer/DeviceExplorerModel.hpp>

#include <QAbstractItemModel>
#include <QStyledItemDelegate>

#include <verdigris>

namespace Device
{
class DeviceInterface;
}

namespace Explorer
{
class DeviceExplorerModel;
/**
 * @brief Displays an address
 *
 * Rows:
 * * Name
 * * Full address
 * * Value
 * * Unit
 * * Type
 * * Domain
 * * Access mode
 * * Bounding mode
 * * Repetition filter
 * * Description
 * * Tags
 * * Extended attributes
 */
class SCORE_PLUGIN_DEVICEEXPLORER_TEST_EXPORT AddressItemModel final
    : public QAbstractItemModel
{
  W_OBJECT(AddressItemModel)
public:
  AddressItemModel(QObject* parent);
  enum Rows
  {
    Name,
    Address,
    Value,
    Type,
    Min,
    Max,
    Values,
    Unit,
    Access,
    Bounding,
    Repetition,
    Count
  };

  void setState(
      DeviceExplorerModel* model, Device::NodePath nodepath,
      const Device::FullAddressSettings& s);
  void clear();

  const Device::FullAddressSettings& settings() const { return m_settings; }

  bool setData(const QModelIndex& index, const QVariant& value, int role) override;
  Qt::ItemFlags flags(const QModelIndex& index) const override;
  QModelIndex index(int row, int column, const QModelIndex& parent) const override;
  QModelIndex parent(const QModelIndex& child) const override;
  int rowCount(const QModelIndex& parent) const override;
  int columnCount(const QModelIndex& parent) const override;
  QVariant valueColumnData(const State::Value& val, int role) const;
  QVariant data(const QModelIndex& index, int role) const override;

  //! The row of `index` for the clipboard: the value of a value row, its text
  //! otherwise. Null for an empty row.
  QMimeData* copyMimeData(const QModelIndex& index) const;
  //! Sets the row of `index` from mime, as an edit of it would.
  bool paste(const QModelIndex& index, const QMimeData* mime);
  bool canPaste(const QModelIndex& index, const QMimeData* mime) const;

private:
  std::optional<ossia::value>
  pastableValue(int row, const ossia::value& current, const QMimeData* mime) const;
  void pushedValue(const State::Address& addr, const ossia::value& v);
  //! The interface of the device of this address: null if it could not be
  //! created.
  Device::DeviceInterface* device() const;
  bool editableName() const;
  int extendedCount() const noexcept;
  QPointer<DeviceExplorerModel> m_model;
  Device::NodePath m_path;
  Device::FullAddressSettings m_settings;
};

class SCORE_PLUGIN_DEVICEEXPLORER_TEST_EXPORT AddressItemDelegate final
    : public QStyledItemDelegate
{
public:
  explicit AddressItemDelegate(QObject* parent = 0);
  ~AddressItemDelegate();

private:
  void paint(
      QPainter* painter, const QStyleOptionViewItem& option,
      const QModelIndex& index) const override;
  QWidget* createEditor(
      QWidget* parent, const QStyleOptionViewItem& option,
      const QModelIndex& index) const override;
  void setEditorData(QWidget* editor, const QModelIndex& index) const override;
  void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index)
      const override;
};

}
