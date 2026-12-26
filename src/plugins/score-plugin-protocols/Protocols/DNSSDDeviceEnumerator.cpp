#include "DNSSDDeviceEnumerator.hpp"

#if defined(OSSIA_DNSSD)
#include <ossia/detail/logger.hpp>
#include <ossia/network/resolve.hpp>

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/basic_resolver.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <QCoreApplication>
#include <QTimer>

#include <wobjectimpl.h>

#include <atomic>
#include <optional>
#include <thread>

namespace Protocols
{
class DNSSDWorker
    : public QObject
    , public servus::Listener

{
  W_OBJECT(DNSSDWorker)
public:
  explicit DNSSDWorker(std::string service)
      : m_service{std::move(service)}
  {
  }

  void instanceResolved(
      const std::string& instance, const std::string& ip, const std::string& port)
  {
    QMap<QString, QString> keys;

    for(auto& k : m_serv->getKeys(instance))
      keys[QString::fromStdString(k)] = QString::fromStdString(m_serv->get(instance, k));

    on_newHost(
        QString::fromStdString(instance), QString::fromStdString(ip),
        QString::fromStdString(port), keys);
  }

  static bool is_num_port(std::string_view v)
  {
    for(char c : v)
      if(c < '0' || c > '9')
        return false;
    return true;
  }

  void instanceAdded(const std::string& instance) override
  {
    // Already registered:
    if(m_instances.count(instance) != 0)
      return;

    m_instances.insert(instance);

    std::string ip = m_serv->get(instance, "servus_ip");
    std::string port = m_serv->get(instance, "servus_port");
    if(!ip.empty() && is_num_port(port))
    {
      return instanceResolved(instance, ip, port);
    }

    std::string host = ip;
    if(host.empty())
      host = m_serv->get(instance, "servus_host");

#if defined(_WIN32)
    if(!host.empty() && host.back() == '.')
      host.pop_back();
#else
    // FQDN resolves much faster
    if(!host.empty() && host.back() != '.')
      host += ".";
#endif

    auto res = ossia::resolve_sync_v4<boost::asio::ip::tcp>(host, port);
    if(res)
    {
      ip = res->host;
      instanceResolved(instance, ip, port);
    }
    else
    {
      qDebug() << "could not resolve host:" << ip.c_str();
    }
  }

  void instanceRemoved(const std::string& instance) override
  {
    if(m_instances.count(instance) != 0)
    {
      m_instances.erase(instance);
      on_removedHost(QString::fromStdString(instance));
    }
  }

  void start()
  {
    if(m_cancelled.load(std::memory_order_relaxed))
      return;

    try
    {
      m_serv.emplace(m_service);
      m_serv->addListener(this);
      m_serv->beginBrowsing(servus::Interface::IF_ALL);
      m_serv->browse(100);
      m_timer = startTimer(250);
    }
    catch(const std::exception& e)
    {
      ossia::logger().error(
          "Cannot look for {} on the network: {}", m_service, e.what());
    }
  }

  void cancel() { m_cancelled.store(true, std::memory_order_relaxed); }

  void stop()
  {
    if(m_timer != -1)
      killTimer(m_timer);
    if(m_serv)
    {
      m_serv->removeListener(this);
      m_serv->endBrowsing();
    }
    this->deleteLater();
  }

  void timerEvent(QTimerEvent* ev) override { m_serv->browse(10); }

  void on_newHost(
      const QString& name, const QString& ip, const QString& port,
      const QMap<QString, QString>& keys) W_SIGNAL(on_newHost, name, ip, port, keys);
  void on_removedHost(QString name) W_SIGNAL(on_removedHost, name);

  const std::string m_service;
  std::optional<servus::Servus> m_serv;
  ossia::flat_set<std::string> m_instances;
  int m_timer{-1};
  std::atomic_bool m_cancelled{};
};
}

W_REGISTER_ARGTYPE(QMap<QString, QString>)
W_OBJECT_IMPL(Protocols::DNSSDWorker)

namespace Protocols
{
static std::once_flag g_dnssd_worker_thread_init = {};
QThread* DNSSDEnumerator::g_dnssd_worker_thread = nullptr;
DNSSDEnumerator::DNSSDEnumerator(const std::string& service)
{
  std::call_once(g_dnssd_worker_thread_init, [] {
    g_dnssd_worker_thread = new QThread;
    g_dnssd_worker_thread->setObjectName("ossia dnssd");
    g_dnssd_worker_thread->start();
    qAddPostRoutine([] {
      g_dnssd_worker_thread->quit();
      g_dnssd_worker_thread->wait();
      delete g_dnssd_worker_thread;
    });
  });
  m_worker = new DNSSDWorker{service};
}

DNSSDEnumerator::~DNSSDEnumerator() { }

void DNSSDEnumerator::start()
{
  m_worker->moveToThread(g_dnssd_worker_thread);
  connect(m_worker, &DNSSDWorker::on_newHost, this, &DNSSDEnumerator::addNewDevice);
  connect(m_worker, &DNSSDWorker::on_removedHost, this, &DNSSDEnumerator::deviceRemoved);

  QMetaObject::invokeMethod(m_worker, &DNSSDWorker::start, Qt::QueuedConnection);
}

void DNSSDEnumerator::stop()
{
  m_worker->cancel();
  QMetaObject::invokeMethod(m_worker, &DNSSDWorker::stop, Qt::QueuedConnection);
}

void DNSSDEnumerator::enumerate(
    std::function<void(const QString&, const Device::DeviceSettings&)> f) const
{
}

#endif
}
