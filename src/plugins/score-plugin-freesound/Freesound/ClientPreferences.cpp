#include <Freesound/Auth.hpp>
#include <Freesound/ClientPreferences.hpp>

#include <QCheckBox>
#include <QDesktopServices>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

namespace Freesound
{
namespace
{
QList<Auth*>& openAccounts()
{
  static QList<Auth*> accounts;
  return accounts;
}

bool connected()
{
  return std::ranges::any_of(openAccounts(), &Auth::connected);
}

class ClientTab final : public Library::External::Tab
{
public:
  explicit ClientTab(QWidget* parent) : Tab{parent}
  {
    auto* layout = new QVBoxLayout{this};
    auto* title = new QLabel{tr("Public client ID"), this};
    layout->addWidget(title);
    m_id = new QLineEdit{this};
    title->setBuddy(m_id);
    m_id->setObjectName(QStringLiteral("freesoundClientId"));
    m_id->setAccessibleName(tr("Freesound public client ID"));
    m_id->setMaxLength(256);
    m_id->setPlaceholderText(Auth::deploymentClientId().isEmpty()
                                 ? tr("Enter your public client ID")
                                 : tr("Using the distributor’s public client ID"));
    layout->addWidget(m_id);
    auto* hint = new QLabel{tr("Use your application’s public ID, not a token or secret. Then connect in Discover."), this};
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* setup = new QPushButton{tr("Registration details"), this};
    setup->setObjectName(QStringLiteral("freesoundRegistrationDetails"));
    setup->setCheckable(true);
    layout->addWidget(setup, 0, Qt::AlignLeft);
    auto* guide = new QWidget{this};
    auto* instructions = new QVBoxLayout{guide};
    instructions->setContentsMargins(0, 0, 0, 0);
    auto* intro = new QLabel{tr("Register a public application with this exact redirect URI:"), guide};
    intro->setWordWrap(true);
    instructions->addWidget(intro);
    auto* redirect = new QLabel{Auth::redirectUri(), guide};
    redirect->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    instructions->addWidget(redirect);
    auto* registration = new QPushButton{tr("Register on Freesound…"), guide};
    registration->setObjectName(QStringLiteral("freesoundRegisterClient"));
    instructions->addWidget(registration, 0, Qt::AlignLeft);
    guide->hide();
    layout->addWidget(guide);
    connect(setup, &QPushButton::toggled, guide, &QWidget::setVisible);
    connect(registration, &QPushButton::clicked, this, [intro] {
      if(!QDesktopServices::openUrl(QUrl{QStringLiteral("https://freesound.org/apiv2/apply/")}))
        intro->setText(tr("Open https://freesound.org/apiv2/apply/ to register a public client with this redirect URI:"));
    });
    m_cleanup = new QCheckBox{tr("Delete old saved credentials on apply"), this};
    m_cleanup->setObjectName(QStringLiteral("freesoundRemoveLegacy"));
    layout->addWidget(m_cleanup);
    m_hint = new QLabel{this};
    m_hint->setWordWrap(true);
    layout->addWidget(m_hint);
    layout->addStretch();
  }

  void reload() override
  {
    m_id->setText(Auth::configuredClientId());
    m_cleanup->setChecked(false);
    for(auto* account : openAccounts())
      connect(account, &Auth::changed, this, &ClientTab::refresh, Qt::UniqueConnection);
    refresh();
  }

  void apply() override
  {
    if(m_cleanup->isChecked())
      Auth::clearLegacyCredentials();
    if(!connected() && m_id->text().trimmed() != Auth::configuredClientId())
    {
      const QString id = m_id->text().trimmed();
      if(openAccounts().empty())
      {
        Auth account{nullptr, nullptr, Auth::Restore::No};
        account.setClientId(id);
      }
      else
        for(auto* account : openAccounts())
          account->setClientId(id);
    }
    reload();
  }

private:
  void refresh()
  {
    const bool active = connected();
    m_id->setReadOnly(active);
    const bool legacy = Auth::hasLegacyCredentials();
    if(!legacy)
      m_cleanup->setChecked(false);
    m_cleanup->setVisible(legacy);
    m_hint->setText(legacy ? tr("This removes the old add-on’s plaintext credentials, not your current sign-in.")
                    : active ? tr("Disconnect in Discover to change your public client ID.")
                             : QString{});
    m_hint->setVisible(!m_hint->text().isEmpty());
  }

  QLineEdit* m_id{};
  QCheckBox* m_cleanup{};
  QLabel* m_hint{};
};
}

void observeAccount(Auth& account)
{
  openAccounts().push_back(&account);
  QObject::connect(&account, &QObject::destroyed, [ptr = &account] { openAccounts().removeOne(ptr); });
}

QString ClientPreferencesFactory::name() const { return QStringLiteral("Freesound"); }
Library::External::Tab* ClientPreferencesFactory::make(const score::ApplicationContext&, QWidget* parent) const
{
  return new ClientTab{parent};
}
}
