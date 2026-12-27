#include "SceneFollowDialog.hpp"

#include <State/ValueConversion.hpp>
#include <State/Widgets/Values/TypeComboBox.hpp>

#include <Process/Commands/EditPort.hpp>
#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>
#include <Process/ProcessContext.hpp>

#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/Interval/Scenes.hpp>
#include <Scenario/Document/State/ItemModel/ValueItemDelegate.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/widgets/HelpInteraction.hpp>

#include <ossia/detail/algorithms.hpp>
#include <ossia/network/base/node_attributes.hpp>
#include <ossia/network/common/extended_types.hpp>
#include <ossia/network/dataspace/dataspace.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <ossia-qt/metatypes.hpp>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QVBoxLayout>

namespace Scenario
{
namespace
{
//! For the controls that offer a list
class NamedValueDelegate final : public QStyledItemDelegate
{
public:
  NamedValueDelegate(
      std::vector<std::pair<QString, ossia::value>> values, QObject* parent)
      : QStyledItemDelegate{parent}
      , m_values{std::move(values)}
  {
  }

private:
  QWidget* createEditor(
      QWidget* parent, const QStyleOptionViewItem&, const QModelIndex&) const override
  {
    auto cb = new QComboBox{parent};
    for(const auto& v : m_values)
      cb->addItem(v.first);
    return cb;
  }
  void setEditorData(QWidget* editor, const QModelIndex& index) const override
  {
    const auto v = index.data(OssiaValueRole).value<ossia::value>();
    const auto it = ossia::find_if(m_values, [&](const auto& n) { return n.second == v; });
    if(it != m_values.end())
      static_cast<QComboBox*>(editor)->setCurrentIndex(it - m_values.begin());
  }
  void setModelData(
      QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override
  {
    const int i = static_cast<QComboBox*>(editor)->currentIndex();
    if(ossia::valid_index(i, m_values))
      model->setData(index, QVariant::fromValue(m_values[i].second), Qt::EditRole);
  }

  std::vector<std::pair<QString, ossia::value>> m_values;
};

const Process::ControlInlet* asControl(const Process::Inlet& inlet)
{
  return qobject_cast<const Process::ControlInlet*>(&inlet);
}

//! What the inlet says of its values, for their editor
Device::AddressSettingsCommon parameterOf(const Process::ControlInlet& control)
{
  Device::AddressSettingsCommon res;
  res.value = control.value();
  res.domain = control.domain();
  res.unit = control.unit();
  if(qobject_cast<const Process::FileChooserBase*>(&control))
    ossia::net::set_extended_type(
        res.extendedAttributes, ossia::filesystem_path_type());
  return res;
}

bool isColor(const State::Unit& unit)
{
  const auto color = unit.get().v.target<ossia::color_u>();
  return color && (color->target<ossia::rgb_u>() || color->target<ossia::rgba_u>());
}

QColor toColor(const ossia::value& v)
{
  const auto c = ossia::convert<ossia::vec4f>(v);
  const auto unit = [](float f) { return std::clamp(f, 0.f, 1.f); };
  return QColor::fromRgbF(
      unit(c[0]), unit(c[1]), unit(c[2]),
      v.get_type() == ossia::val_type::VEC4F ? unit(c[3]) : 1.f);
}
}

SceneFollowModel::SceneFollowModel(
    const Process::Inlet& inlet, Process::SceneSettings scenes,
    Process::SceneFollow follow, QObject* parent)
    : QAbstractTableModel{parent}
    , m_scenes{std::move(scenes)}
    , m_follow{std::move(follow)}
    , m_default{0.f}
{
  if(auto control = asControl(inlet))
  {
    m_named = control->namedValues();
    m_default = control->value();
    m_color = isColor(control->unit());
  }
  else if(!m_follow.values.empty())
  {
    m_default = m_follow.values.begin()->second;
  }
  else if(m_follow.otherwise)
  {
    m_default = *m_follow.otherwise;
  }
}

void SceneFollowModel::setType(ossia::val_type t)
{
  if(t == type() || t == ossia::val_type::NONE)
    return;
  beginResetModel();
  m_default = ossia::init_value(t);
  for(auto& [id, v] : m_follow.values)
    v = ossia::convert(v, t);
  if(m_follow.otherwise)
    m_follow.otherwise = ossia::convert(*m_follow.otherwise, t);
  endResetModel();
}

void SceneFollowModel::setFollow(Process::SceneFollow follow)
{
  beginResetModel();
  m_follow = std::move(follow);
  endResetModel();
}

const ossia::value* SceneFollowModel::value(int row) const
{
  if(ossia::valid_index(row, m_scenes.scenes))
  {
    const auto it = m_follow.values.find(m_scenes.scenes[row].id);
    return it != m_follow.values.end() ? &it->second : nullptr;
  }
  return m_follow.otherwise ? &*m_follow.otherwise : nullptr;
}

void SceneFollowModel::clear(int row)
{
  if(ossia::valid_index(row, m_scenes.scenes))
    m_follow.values.erase(m_scenes.scenes[row].id);
  else if(row == std::ssize(m_scenes.scenes))
    m_follow.otherwise.reset();
  else
    return;
  dataChanged(index(row, 1), index(row, 1));
}

int SceneFollowModel::rowCount(const QModelIndex& parent) const
{
  return parent.isValid() ? 0 : m_scenes.scenes.size() + 1;
}

int SceneFollowModel::columnCount(const QModelIndex& parent) const
{
  return parent.isValid() ? 0 : 2;
}

QVariant SceneFollowModel::data(const QModelIndex& index, int role) const
{
  const int row = index.row();
  if(!index.isValid() || row >= rowCount())
    return {};
  const auto scene
      = ossia::valid_index(row, m_scenes.scenes) ? &m_scenes.scenes[row] : nullptr;
  if(index.column() == 0)
  {
    if(role == Qt::DisplayRole)
      return scene ? Process::sceneText(row, scene->name) : tr("Other scenes");
    if(role == Qt::DecorationRole && scene)
      return scene->color.getBrush().color();
    return {};
  }

  const auto v = value(row);
  switch(role)
  {
    case Qt::DisplayRole: {
      if(!v)
        return scene && m_follow.otherwise ? tr("As the other scenes")
                                           : tr("Keeps the last value");
      const auto it
          = ossia::find_if(m_named, [&](const auto& n) { return n.second == *v; });
      if(it != m_named.end())
        return it->first;
      if(m_color)
        return toColor(*v).name(
            v->get_type() == ossia::val_type::VEC4F ? QColor::HexArgb : QColor::HexRgb);
      return State::convert::toPrettyString(*v);
    }
    case Qt::DecorationRole:
      return m_color && v ? QVariant{toColor(*v)} : QVariant{};
    case OssiaValueRole:
      return QVariant::fromValue(v ? *v : m_default);
    default:
      return {};
  }
}

QVariant SceneFollowModel::headerData(int section, Qt::Orientation o, int role) const
{
  if(o != Qt::Horizontal || role != Qt::DisplayRole)
    return QAbstractTableModel::headerData(section, o, role);
  return section == 0 ? tr("Scene") : tr("Value");
}

bool SceneFollowModel::setData(const QModelIndex& index, const QVariant& v, int role)
{
  if(role != Qt::EditRole || index.column() != 1)
    return false;
  auto value = v.value<ossia::value>();
  if(m_default.valid() && value.valid())
    value = ossia::convert(value, m_default);
  if(!Process::canFollowScenes(value))
    return false;
  const int row = index.row();
  if(ossia::valid_index(row, m_scenes.scenes))
    m_follow.values.insert_or_assign(m_scenes.scenes[row].id, std::move(value));
  else
    m_follow.otherwise = std::move(value);
  dataChanged(index, index);
  return true;
}

Qt::ItemFlags SceneFollowModel::flags(const QModelIndex& index) const
{
  auto f = QAbstractTableModel::flags(index);
  if(index.column() == 1)
    f |= Qt::ItemIsEditable;
  return f;
}

SceneFollowDialog::SceneFollowDialog(
    const Process::Inlet& inlet, const IntervalModel& interval,
    const score::DocumentContext& ctx, QWidget* parent)
    : QDialog{parent}
    , m_inlet{&inlet}
    , m_interval{&interval}
    , m_ctx{ctx}
{
  setWindowTitle(tr("%1 follows the scenes of %2")
                     .arg(inlet.name(), interval.metadata().getName()));
  setAttribute(Qt::WA_DeleteOnClose);

  const auto path = score::IDocument::unsafe_path(interval);
  const auto& scenes = *interval.scenes();
  const auto saved = inlet.savedSceneFollow();
  m_model = new SceneFollowModel{
      inlet, scenes,
      saved ? Process::resolveFollow(inlet, *saved, path, scenes)
            : Process::makeFollow(inlet, path, scenes),
      this};

  auto lay = new QVBoxLayout{this};
  auto title = new QLabel{
      tr("Value of %1 in each scene of %2")
          .arg(displayName(inlet), interval.metadata().getName()),
      this};
  title->setTextFormat(Qt::PlainText);
  title->setWordWrap(true);
  lay->addWidget(title);
  m_table = new QTableView{this};
  m_table->setObjectName(QStringLiteral("SceneFollow"));
  m_table->setModel(m_model);
  m_table->verticalHeader()->hide();
  m_table->horizontalHeader()->setStretchLastSection(true);
  m_table->horizontalHeader()->resizeSection(0, 170);
  m_table->setWordWrap(false);
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  auto control = asControl(inlet);
  if(auto named = control ? control->namedValues()
                          : std::vector<std::pair<QString, ossia::value>>{};
     !named.empty())
    m_table->setItemDelegateForColumn(
        1, new NamedValueDelegate{std::move(named), m_table});
  else if(control)
    m_table->setItemDelegateForColumn(
        1, new ValueItemDelegate{1, parameterOf(*control), m_table});
  else
    m_table->setItemDelegateForColumn(1, new ValueItemDelegate{1, m_table});
  if(!control)
  {
    auto type = new State::TypeComboBox{this};
    type->setObjectName(QStringLiteral("SceneFollowType"));
    type->removeItem(type->findData(QVariant::fromValue(ossia::val_type::NONE)));
    type->set(m_model->type());
    score::setHelp(type, tr("Type of the values that the inlet takes"));
    connect(type, &State::TypeComboBox::changed, m_model, &SceneFollowModel::setType);
    auto row = new QHBoxLayout;
    row->addWidget(new QLabel{tr("Type"), this});
    row->addWidget(type, 1);
    lay->addLayout(row);
  }
  lay->addWidget(m_table);

  auto buttons = new QDialogButtonBox{
      QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, this};
  auto clear = buttons->addButton(tr("No value"), QDialogButtonBox::ActionRole);
  score::setHelp(
      clear, tr("The selected scenes do not set the input: it takes the value of the "
                "other scenes if there is one, else it keeps the last"));
  auto match = buttons->addButton(tr("Match names"), QDialogButtonBox::ActionRole);
  score::setHelp(
      match, tr("Fill the table again: by the names the inlet and the scenes have in "
                "common, else in order"));
  clear->setAutoDefault(false);
  match->setAutoDefault(false);
  buttons->button(QDialogButtonBox::Ok)->setDefault(true);
  lay->addWidget(buttons);

  connect(clear, &QPushButton::clicked, this, [this] {
    for(const auto& i : m_table->selectionModel()->selectedRows())
      m_model->clear(i.row());
  });
  connect(match, &QPushButton::clicked, this, [this] {
    if(m_inlet && m_interval && m_interval->scenes())
      m_model->setFollow(
          Process::makeFollow(
              *m_inlet, score::IDocument::unsafe_path(*m_interval),
              *m_interval->scenes()));
  });
  connect(buttons, &QDialogButtonBox::accepted, this, [this] { accept(); });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  connect(&inlet, &QObject::destroyed, this, &QDialog::reject);
  const auto selected = [clear, this] {
    clear->setEnabled(m_table->selectionModel()->hasSelection());
  };
  connect(
      m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this, selected);
  selected();
  resize(400, 320);
}

SceneFollowDialog::~SceneFollowDialog() = default;

void SceneFollowDialog::accept()
{
  if(m_inlet)
  {
    const auto saved = m_inlet->savedSceneFollow();
    auto follow = m_model->follow();
    follow.enabled = !saved || saved->enabled;
    if(const auto control = asControl(*m_inlet))
      Process::holdPatterns(follow, control->patterns());
    if(!saved || !(*saved == follow))
      CommandDispatcher<>{m_ctx.commandStack}.submit(
          new Process::SetSceneFollow{*m_inlet, std::move(follow)});
  }
  QDialog::accept();
}

//! The menus of the patterns of a sequencer have that
static bool hasPatterns(const Process::Inlet& inlet)
{
  const auto control = asControl(inlet);
  return control && !control->patterns().empty();
}

static bool
openFollowDialog(const Process::Port& port, const score::DocumentContext& doc)
{
  const auto inlet = qobject_cast<const Process::Inlet*>(&port);
  if(!inlet || !Process::canFollowScenes(*inlet) || hasPatterns(*inlet))
    return false;
  const auto owner = closestParentWithScenes(*inlet);
  if(!owner)
    return false;
  auto dialog = new SceneFollowDialog{
      *inlet, *owner.interval, doc, score::GUIAppContext().mainWindow};
  dialog->open();
  return true;
}

bool SceneFollowMenu::openFollowedValues(
    const Process::Port& port, const score::DocumentContext& doc)
{
  return openFollowDialog(port, doc);
}

bool SceneFollowMenu::canFollow(const Process::Port& port) const
{
  return bool(closestParentWithScenes(static_cast<const QObject&>(port)));
}

void SceneFollowMenu::onCanFollowChanged(
    const Process::Port& port, const QObject& receiver, std::function<void()> f)
{
  onScenesChanged(port, receiver, std::move(f));
}

void SceneFollowMenu::setupMenu(
    QMenu& menu, const Process::Port& port, const Process::Context& ctx)
{
  setupInspectorMenu(menu, port, ctx);
}

void SceneFollowMenu::setupInspectorMenu(
    QMenu& menu, const Process::Port& port, const score::DocumentContext& doc)
{
  auto inlet = qobject_cast<const Process::Inlet*>(&port);
  if(!inlet || !Process::canFollowScenes(*inlet))
    return;

  if(const auto owner = closestParentWithScenes(*inlet); owner && !hasPatterns(*inlet))
  {
    auto act = menu.addAction(
        inlet->savedSceneFollow() ? QObject::tr("Value in each scene...")
                             : QObject::tr("Follow the scenes..."));
    QObject::connect(
        act, &QAction::triggered, owner.interval,
        [inlet = QPointer{inlet}, &doc] {
      if(inlet)
        openFollowDialog(*inlet, doc);
    }, Qt::QueuedConnection);
  }
  if(const auto follow = inlet->savedSceneFollow();
     follow && (!follow->automatic || closestParentWithScenes(*inlet)))
  {
    auto act = menu.addAction(QObject::tr("Stop following the scenes"));
    QObject::connect(act, &QAction::triggered, inlet, [inlet, &doc] {
      CommandDispatcher<>{doc.commandStack}.submit(
          new Process::SetSceneFollow{*inlet, std::nullopt});
    }, Qt::QueuedConnection);
  }
}
}
