#include "MessagesDialog.hpp"

#include <Device/Address/AddressSettings.hpp>
#include <Device/Node/DeviceNode.hpp>

#include <Process/Dataflow/AddressAccessorEditWidget.hpp>

#include <Explorer/Explorer/DeviceExplorerModel.hpp>
#include <Explorer/Explorer/ValueEditors.hpp>

#include <score/model/Skin.hpp>
#include <score/widgets/HelpInteraction.hpp>
#include <score/widgets/MarginLess.hpp>
#include <score/widgets/TimeSpinBox.hpp>

#include <ossia/detail/math.hpp>
#include <ossia/network/common/destination_qualifiers.hpp>

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScreen>

#include <Messages/LaneTargets.hpp>
#include <Messages/MessagesView.hpp>

namespace Messages
{
const Device::AddressSettings*
settingsOf(const score::DocumentContext& ctx, const State::AddressAccessor& addr)
{
  if(auto* explorer = Explorer::try_deviceExplorerFromContext(ctx))
    if(auto* node = explorer->findNode(addr.address))
      return node->target<Device::AddressSettings>();
  return nullptr;
}

ossia::value newValue(
    const score::DocumentContext& ctx, const State::AddressAccessor& addr,
    const ossia::value& current)
{
  // By name: a number would be another scene once one is removed
  if(const auto* scenes = launchedScenes(addr, ctx); scenes && !scenes->scenes.empty())
  {
    const auto* scene = scenes->find(current);
    return (scene ? scene->name : scenes->scenes.front().name).toStdString();
  }
  return current.valid() ? current : ossia::value{0.f};
}

namespace
{
//! The scenes of an interval, by name
class SceneEditor final : public Explorer::AddressValueWidget
{
public:
  SceneEditor(const Process::SceneSettings& scenes, QWidget* parent)
      : AddressValueWidget{parent}
      , m_scenes{scenes}
  {
    m_lay.addWidget(&m_box);
    setFocusProxy(&m_box);
    QPixmap swatch{10, 10};
    for(const auto& s : m_scenes.scenes)
    {
      swatch.fill(s.color.getBrush().color());
      m_box.addItem(QIcon{swatch}, Process::sceneText(m_scenes, s.id));
    }
    connect(&m_box, &QComboBox::activated, this, [this](int i) {
      // The one that is not there is only shown
      if(m_box.count() > std::ssize(m_scenes.scenes) && i < std::ssize(m_scenes.scenes))
        m_box.removeItem(m_box.count() - 1);
      m_chosen = true;
      markEdited();
      editingFinished();
    });
  }

private:
  ossia::value getImpl() const override
  {
    const int i = m_box.currentIndex();
    if(!ossia::valid_index(i, m_scenes.scenes))
      return m_value;
    // As it was written, by index for instance, until another one is chosen
    if(!m_chosen)
      return m_value;
    return m_scenes.scenes[i].name.toStdString();
  }

  void setImpl(ossia::value v) override
  {
    m_value = std::move(v);
    m_chosen = false;
    const int count = int(m_scenes.scenes.size());
    while(m_box.count() > count)
      m_box.removeItem(count);
    if(const auto* s = m_scenes.find(m_value))
    {
      m_box.setCurrentIndex(int(s - m_scenes.scenes.data()));
      return;
    }
    m_box.addItem(QObject::tr("%1 (no such scene)").arg(shortText(m_value)));
    m_box.setItemData(
        count, QBrush{score::Skin::instance().Warn2.color()}, Qt::ForegroundRole);
    m_box.setCurrentIndex(count);
  }

  bool hasTextForm() const noexcept override { return false; }

  score::MarginLess<QHBoxLayout> m_lay{this};
  QComboBox m_box;
  Process::SceneSettings m_scenes;
  ossia::value m_value;
  bool m_chosen{};
};
}

Explorer::AddressValueWidget* makeValueEditor(
    const score::DocumentContext& ctx, const State::AddressAccessor& addr,
    const ossia::value& value, QWidget* parent)
{
  if(!value.valid() || value.get_type() == ossia::val_type::IMPULSE)
    return nullptr;
  if(const auto* scenes = launchedScenes(addr, ctx))
  {
    auto* editor = new SceneEditor{*scenes, parent};
    editor->set(value);
    return editor;
  }
  Device::AddressSettingsCommon settings;
  // The device's own domain and unit, for the whole of its parameter
  const auto& qualifiers = addr.qualifiers.get();
  if(const auto* node = settingsOf(ctx, addr);
     node && qualifiers.accessors.empty() && !qualifiers.unit)
    settings = *node;
  settings.value = value;
  settings.ioType = ossia::access_mode::BI;

  auto* editor = Explorer::make_value_widget(settings, parent);
  if(editor)
    editor->set(value);
  return editor;
}

std::optional<MessageForm>
askMessage(const score::DocumentContext& ctx, const MessageForm& before, QPoint pos)
{
  QDialog dialog{qApp->activeWindow()};
  auto* lay = new QFormLayout{&dialog};
  auto* buttons
      = new QDialogButtonBox{QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog};
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  auto* ok = buttons->button(QDialogButtonBox::Ok);
  // Enter never cancels, also while OK is disabled
  buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
  ok->setDefault(true);

  MessageForm form = before;
  QLineEdit* line{};
  // The address that is shown is not the one of the form yet
  bool typed = false, pending = false;
  // The Enter which ends the address does not end the dialog.
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
    if(typed && line)
      line->editingFinished();
    if(form.address.isSet() && !pending)
      dialog.accept();
  });

  Explorer::AddressValueWidget* editor{};
  bool valueEdited = false;
  const auto showValue = [&] {
    if(editor)
      lay->removeRow(editor);
    editor = makeValueEditor(ctx, form.address, form.value, &dialog);
    if(editor)
    {
      lay->insertRow(2, QObject::tr("Value"), editor);
      QObject::connect(
          editor, &Explorer::AddressValueWidget::valueEdited, &dialog,
          [&] { valueEdited = true; });
      editor->setFocus(Qt::TabFocusReason);
    }
  };

  if(before.address.isSet())
  {
    const auto text = before.address.toString_unsafe();
    dialog.setWindowTitle(text);
    auto* address = new QLabel{&dialog};
    address->setText(address->fontMetrics().elidedText(text, Qt::ElideMiddle, 320));
    address->setToolTip(text);
    lay->addRow(QObject::tr("Address"), address);
  }
  else
  {
    dialog.setWindowTitle(QObject::tr("Add a message"));
    auto* address = new Process::AddressAccessorEditWidget{ctx, &dialog};
    address->setMinimumWidth(320);
    score::setHelp(
        address, QObject::tr(
                     "The address the message is sent to. Right-click to pick it "
                     "among those of the devices, or to learn it."));
    address->setPlaceholderText(QObject::tr("device:/address"));
    ok->setEnabled(false);
    line = address->findChild<QLineEdit*>();
    if(line)
    {
      line->setFocus();
      QObject::connect(line, &QLineEdit::textEdited, ok, [&, ok](const QString& text) {
        typed = true;
        ok->setEnabled(!text.trimmed().isEmpty());
      });
    }
    lay->addRow(QObject::tr("Address"), address);
    // The row of the value would move OK from under the mouse.
    QObject::connect(ok, &QPushButton::released, &dialog, [&] {
      if(form.address.isSet() && !editor)
        showValue();
    }, Qt::QueuedConnection);
    QObject::connect(
        address, &Process::AddressAccessorEditWidget::addressChanged, &dialog,
        [&](const Device::FullAddressAccessorSettings& a) {
      typed = false;
      pending = a.address != form.address;
    });
    // Queued: the Enter that ends the address is not the one that ends the
    // dialog
    QObject::connect(
        address, &Process::AddressAccessorEditWidget::addressChanged, &dialog,
        [&](const Device::FullAddressAccessorSettings& a) {
      pending = false;
      if(a.address == form.address)
        return;
      form.address = a.address;
      const bool valid = !a.address.address.path.isEmpty();
      form.value
          = valid ? newValue(ctx, a.address, a.value) : ossia::value{};
      const auto shown = editor ? editor->get() : ossia::value{};
      const bool sameType = shown.get_type() == form.value.get_type();
      if(valid && editor && valueEdited && !launchedScenes(a.address, ctx)
         && (sameType || !a.value.valid()))
        form.value = shown;
      else
        valueEdited = false;
      ok->setEnabled(valid);
      if(ok->isDown())
      {
        if(!editor || form.value == shown)
          return;
        ok->setDown(false);
      }
      showValue();
      dialog.adjustSize();
    }, Qt::QueuedConnection);
  }

  auto* date = new score::TimeSpinBox{&dialog};
  date->setTime(before.date);
  score::setHelp(date, QObject::tr("When it is sent, from the start of the process"));
  lay->addRow(QObject::tr("Date"), date);
  if(before.address.isSet())
    showValue();
  lay->addRow(buttons);

  dialog.adjustSize();
  if(const auto* screen = QGuiApplication::screenAt(pos))
  {
    const auto area = screen->availableGeometry();
    const auto size = dialog.sizeHint();
    pos.setX(
        std::clamp(
            pos.x(), area.left(), std::max(area.left(), area.right() - size.width())));
    pos.setY(
        std::clamp(
            pos.y(), area.top(), std::max(area.top(), area.bottom() - size.height())));
  }
  dialog.move(pos);
  if(dialog.exec() != QDialog::Accepted)
    return {};
  form.date = date->time();
  if(editor)
    form.value = editor->get();
  if(!form.address.isSet() || !form.value.valid())
    return {};
  return form;
}
}
