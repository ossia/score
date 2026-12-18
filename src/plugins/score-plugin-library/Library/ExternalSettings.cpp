#include <Library/ExternalSettingsFactory.hpp>

#include <score/application/ApplicationContext.hpp>

#include <QCheckBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpressionValidator>

#include <algorithm>

#include <wobjectimpl.h>
W_OBJECT_IMPL(Library::External::Model)

namespace Library::External
{
namespace
{
constexpr std::size_t index(Service service) { return static_cast<std::size_t>(service); }

QString serviceName(Service service)
{
  switch(service)
  {
    case Service::Unsplash: return QStringLiteral("Unsplash");
    case Service::Pexels: return QStringLiteral("Pexels");
    case Service::Shadertoy: return QStringLiteral("Shadertoy");
  }
  Q_UNREACHABLE();
}
}

Model::Model(const UuidKey<score::SettingsDelegateFactory>& k, QSettings&, const score::ApplicationContext&)
    : SettingsDelegateModel{k, nullptr}
    , m_deployment{qgetenv("SCORE_UNSPLASH_ACCESS_KEY").trimmed(), qgetenv("SCORE_PEXELS_API_KEY").trimmed(),
                   qgetenv("SCORE_SHADERTOY_API_KEY").trimmed()}
    , m_deploymentOffline{qgetenv("SCORE_UNSPLASH_OFFLINE_IMPORT") == "1"}
{
}

bool Model::hasDeploymentKey(Service service) const { return !m_deployment[index(service)].isEmpty(); }

QByteArray Model::key(Service service) const
{
  return (hasDeploymentKey(service) ? m_deployment : m_session)[index(service)];
}

bool Model::offlineCopiesAllowed() const
{
  return hasDeploymentKey(Service::Unsplash) ? m_deploymentOffline : m_sessionOffline;
}

bool Model::sessionOfflineCopiesAuthorized() const { return m_sessionOffline; }

void Model::setSessionKey(Service service, QByteArray key)
{
  if(hasDeploymentKey(service)) return;
  key = std::move(key).trimmed();
  if(m_session[index(service)] == key) return;
  m_session[index(service)] = std::move(key);
  if(service == Service::Unsplash) m_sessionOffline = false;
  changed();
}

void Model::setSessionOfflineCopiesAuthorized(bool allow)
{
  if(hasDeploymentKey(Service::Unsplash) || m_session[index(Service::Unsplash)].isEmpty()
     || m_sessionOffline == allow)
    return;
  m_sessionOffline = allow;
  changed();
}

Tab::~Tab() = default;
TabFactory::~TabFactory() = default;
TabFactoryList::~TabFactoryList() = default;

namespace
{
class KeyTab final : public Tab
{
public:
  KeyTab(Model& model, Service service, QWidget* parent)
      : Tab{parent}, m_model{model}, m_service{service}
  {
    const auto name = serviceName(service);
    const bool managed = model.hasDeploymentKey(service);
    const auto prefix = name.toLower();
    setObjectName(prefix + QStringLiteral("SettingsPage"));
    auto* layout = new QFormLayout{this};
    layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_key = new QLineEdit{this};
    m_key->setObjectName(prefix + QStringLiteral("SettingsKey"));
    m_key->setAccessibleName(tr("%1 API key").arg(name));
    m_key->setEchoMode(QLineEdit::Password);
    m_key->setInputMethodHints(Qt::ImhHiddenText | Qt::ImhSensitiveData | Qt::ImhNoPredictiveText);
    m_key->setMaxLength(service == Service::Shadertoy ? 256 : 512);
    m_key->setValidator(new QRegularExpressionValidator{QRegularExpression{QStringLiteral("[\\x20-\\x7e]*")}, m_key});
    m_key->setPlaceholderText(managed ? tr("Set by this installation") : tr("Not saved after you quit"));
    m_key->setEnabled(!managed);
    layout->addRow(tr("API key:"), m_key);

    if(service == Service::Unsplash)
    {
      m_offline = new QCheckBox{tr("Unsplash permits offline copies with this key"), this};
      m_offline->setObjectName(QStringLiteral("unsplashSettingsOfflineCopies"));
      layout->addRow(QString{}, m_offline);
      m_offline->setToolTip(managed ? tr("Set by this installation")
                                  : tr("Enable only if Unsplash has approved offline storage for your integration."));
      connect(m_key, &QLineEdit::textChanged, this, [this](const QString& value) {
        m_offline->setChecked(false);
        m_offline->setEnabled(!value.trimmed().isEmpty());
      });
    }
  }

  void reload() override
  {
    const bool managed = m_model.hasDeploymentKey(m_service);
    m_key->setText(managed ? QString{} : QString::fromLatin1(m_model.key(m_service)));
    if(m_offline)
    {
      m_offline->setEnabled(!managed && !m_key->text().isEmpty());
      m_offline->setChecked(m_model.offlineCopiesAllowed());
    }
  }

  void apply() override
  {
    if(m_model.hasDeploymentKey(m_service)) return;
    const auto text = m_key->text();
    if(std::any_of(text.cbegin(), text.cend(), [](QChar c) { return c.unicode() < 0x20 || c.unicode() > 0x7e; }))
      return;
    m_model.setSessionKey(m_service, text.toLatin1());
    if(m_offline) m_model.setSessionOfflineCopiesAuthorized(m_offline->isChecked());
  }

private:
  Model& m_model;
  Service m_service;
  QLineEdit* m_key{};
  QCheckBox* m_offline{};
};
}

QString KeyTabFactory::name() const { return serviceName(m_service); }
Tab* KeyTabFactory::make(const score::ApplicationContext& ctx, QWidget* parent) const
{
  return new KeyTab{ctx.settings<Model>(), m_service, parent};
}

Pages::Pages(QWidget* general)
{
  setObjectName(QStringLiteral("librarySettingsTabs"));
  setAccessibleName(tr("Library settings"));
  addTab(general, tr("General"));
}

void Pages::showEvent(QShowEvent* event)
{
  if(count() == 1)
  {
    const auto& ctx = score::AppContext();
    for(const auto& factory : ctx.interfaces<TabFactoryList>())
    {
      if(auto* page = factory.make(ctx, this))
      {
        const auto title = factory.name();
        int i = 1;
        while(i < count() && tabText(i).localeAwareCompare(title) < 0) ++i;
        insertTab(i, page, title);
      }
    }
  }
  if(!m_editing)
  {
    for(int i = 1; i < count(); ++i) static_cast<Tab*>(widget(i))->reload();
    m_editing = true;
  }
  QTabWidget::showEvent(event);
}

void Pages::finish(bool accept)
{
  if(!m_editing) return;
  for(int i = 1; i < count(); ++i)
  {
    auto& tab = *static_cast<Tab*>(widget(i));
    if(accept) tab.apply();
    else tab.reload();
  }
  m_editing = false;
}
} // namespace Library::External
