#include "SettingsWidget.hpp"

#include <score/application/ApplicationContext.hpp>

#include <ossia/detail/algorithms.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QVBoxLayout>

namespace Sync
{
namespace
{
class IntSpinBox final : public QSpinBox
{
public:
  IntSpinBox(std::optional<int> all, QWidget* parent)
      : QSpinBox{parent}
      , m_all{all}
  {
  }

protected:
  QString textFromValue(int v) const override
  {
    return m_all && v == *m_all ? tr("All") : QSpinBox::textFromValue(v);
  }
  int valueFromText(const QString& text) const override
  {
    return m_all && text == tr("All") ? *m_all : QSpinBox::valueFromText(text);
  }
  QValidator::State validate(QString& text, int& pos) const override
  {
    if(m_all && tr("All").startsWith(text, Qt::CaseInsensitive) && !text.isEmpty())
      return text.compare(tr("All"), Qt::CaseInsensitive) == 0 ? QValidator::Acceptable
                                                                : QValidator::Intermediate;
    return QSpinBox::validate(text, pos);
  }

private:
  std::optional<int> m_all;
};

QWidget* makeOptionWidget(const Option& o, QWidget* parent)
{
  switch(o.type)
  {
    case Option::Bool: {
      auto w = new QCheckBox{o.label, parent};
      w->setChecked(o.defaultValue == "1" || o.defaultValue == "true");
      return w;
    }
    case Option::Int: {
      auto w = new IntSpinBox{o.all, parent};
      w->setRange(int(o.min), int(o.max));
      w->setSuffix(o.suffix);
      w->setValue(o.defaultValue.toInt());
      return w;
    }
    case Option::Double: {
      auto w = new QDoubleSpinBox{parent};
      w->setRange(o.min, o.max);
      w->setDecimals(3);
      w->setSuffix(o.suffix);
      w->setValue(o.defaultValue.toDouble());
      return w;
    }
    case Option::String: {
      auto w = new QLineEdit{o.defaultValue, parent};
      return w;
    }
    case Option::Choice: {
      auto w = new QComboBox{parent};
      for(int i = 0; i < o.values.size(); i++)
        w->addItem(i < o.labels.size() ? o.labels[i] : o.values[i], o.values[i]);
      w->setCurrentIndex(std::max(0, int(o.values.indexOf(o.defaultValue))));
      return w;
    }
  }
  return nullptr;
}

QString optionValue(const Option& o, const QWidget* w)
{
  switch(o.type)
  {
    case Option::Bool:
      return static_cast<const QCheckBox*>(w)->isChecked() ? "1" : "0";
    case Option::Int:
      return QString::number(static_cast<const QSpinBox*>(w)->value());
    case Option::Double:
      return QString::number(static_cast<const QDoubleSpinBox*>(w)->value());
    case Option::Choice:
      return static_cast<const QComboBox*>(w)->currentData().toString();
    case Option::String:
      return static_cast<const QLineEdit*>(w)->text();
  }
  return {};
}

void setOptionValue(const Option& o, QWidget* w, const QString& v)
{
  switch(o.type)
  {
    case Option::Bool:
      static_cast<QCheckBox*>(w)->setChecked(v == "1" || v == "true");
      break;
    case Option::Int:
      static_cast<QSpinBox*>(w)->setValue(v.toInt());
      break;
    case Option::Double:
      static_cast<QDoubleSpinBox*>(w)->setValue(v.toDouble());
      break;
    case Option::String:
      static_cast<QLineEdit*>(w)->setText(v);
      break;
    case Option::Choice: {
      auto cb = static_cast<QComboBox*>(w);
      if(int i = cb->findData(v); i >= 0)
        cb->setCurrentIndex(i);
      break;
    }
  }
}
}

SettingsWidget::SettingsWidget(
    const UuidKey<Device::ProtocolFactory>& protocol,
    std::vector<const EndpointFactory*> factories, QWidget* parent)
    : Device::SyncSettingsWidget{parent}
    , m_protocol{protocol}
{
  auto lay = new QVBoxLayout{this};
  auto grid = new QGridLayout;
  grid->setColumnStretch(1, 1);
  lay->addLayout(grid);
  lay->addStretch(1);

  int row = 0;
  for(auto f : factories)
  {
    Row r;
    r.factory = f;
    r.enabled = new QCheckBox{f->prettyName(), this};
    grid->addWidget(r.enabled, row, 0);

    r.options = new QWidget{this};
    auto opts = new QHBoxLayout{r.options};
    opts->setContentsMargins(0, 0, 0, 0);
    for(const auto& o : f->options())
    {
      QWidget* label{};
      if(o.type != Option::Bool)
      {
        label = new QLabel{o.label, r.options};
        opts->addWidget(label);
      }
      auto w = makeOptionWidget(o, r.options);
      opts->addWidget(w);
      r.values.push_back({o, w, label});
    }
    opts->addStretch(1);
    grid->addWidget(r.options, row, 1);
    r.options->setEnabled(false);
    connect(r.enabled, &QCheckBox::toggled, r.options, &QWidget::setEnabled);
    connect(r.enabled, &QCheckBox::toggled, this, [this] {
      if(rowsChanged)
        rowsChanged();
    });

    m_rows.push_back(std::move(r));
    row++;
  }
  setDirections({});
}

void SettingsWidget::setDirections(Device::SyncDirections d)
{
  for(auto& r : m_rows)
  {
    r.receive = d.receive && r.factory->canReceive(m_protocol);
    r.send = d.send && r.factory->canSend(m_protocol);
    const bool shown = r.receive || r.send;
    r.enabled->setVisible(shown);
    r.options->setVisible(shown);
    for(auto& v : r.values)
    {
      const bool vis = (!v.option.sendOnly || r.send) && (!v.option.receiveOnly || r.receive);
      v.widget->setVisible(vis);
      if(v.label)
        v.label->setVisible(vis);
    }
  }
  if(rowsChanged)
    rowsChanged();
}

int SettingsWidget::shownRows() const noexcept
{
  return int(ossia::count_if(m_rows, [](const Row& r) { return r.receive || r.send; }));
}

int SettingsWidget::enabledRows() const noexcept
{
  return int(ossia::count_if(m_rows, [](const Row& r) {
    return (r.receive || r.send) && r.enabled->isChecked();
  }));
}

std::vector<Device::SyncEndpointSettings> SettingsWidget::settings() const
{
  std::vector<Device::SyncEndpointSettings> res;
  for(const auto& r : m_rows)
  {
    if(!r.enabled->isChecked() || !(r.receive || r.send))
      continue;
    Device::SyncEndpointSettings s;
    s.kind = r.factory->kind();
    s.receive = r.receive;
    s.send = r.send;
    for(const auto& v : r.values)
      if((!v.option.sendOnly || r.send) && (!v.option.receiveOnly || r.receive))
        s.options[v.option.key] = optionValue(v.option, v.widget);
    res.push_back(std::move(s));
  }
  return res;
}

void SettingsWidget::setSettings(const std::vector<Device::SyncEndpointSettings>& all)
{
  for(auto& r : m_rows)
  {
    r.enabled->setChecked(false);
    for(auto& v : r.values)
      setOptionValue(v.option, v.widget, v.option.defaultValue);
    for(const auto& s : all)
    {
      if(s.kind != r.factory->kind())
        continue;
      r.enabled->setChecked(s.receive || s.send);
      for(auto& v : r.values)
        if(auto it = s.options.find(v.option.key); it != s.options.end())
          setOptionValue(v.option, v.widget, *it);
    }
  }
}

Device::SyncSettingsWidget* SettingsFactory::make(
    const UuidKey<Device::ProtocolFactory>& protocol, QWidget* parent) const
{
  std::vector<const EndpointFactory*> supported;
  for(auto& f : score::AppContext().interfaces<EndpointFactoryList>())
    if(f.supports(protocol) && (f.canReceive(protocol) || f.canSend(protocol)))
      supported.push_back(&f);
  if(supported.empty())
    return nullptr;
  return new SettingsWidget{protocol, std::move(supported), parent};
}
}
