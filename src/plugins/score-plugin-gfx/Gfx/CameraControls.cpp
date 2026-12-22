#include "CameraControls.hpp"

#include <ossia/detail/lockfree_queue.hpp>
#include <ossia/math/safe_math.hpp>
#include <ossia/network/base/node.hpp>
#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>
#include <ossia/network/domain/domain.hpp>
#include <ossia/network/value/value_conversion.hpp>

#include <QDebug>

#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <utility>

namespace Gfx
{
CameraControlBackend::~CameraControlBackend() = default;

struct CameraControls::Worker
{
  static constexpr std::size_t absent = std::size_t(-1);

  struct Pending
  {
    std::optional<double> value;
    std::optional<bool> mode;
  };
  //! The last write asked for, whatever thread it comes from.
  struct Request
  {
    static constexpr uint64_t none = ~uint64_t{};
    std::atomic<uint64_t> value{none};
    std::atomic<int8_t> mode{-1};
    //! The parameter holds a value that was refused.
    std::atomic_bool refused{};

    // The mode first: of a value and a mode sent together, a value left for
    // the next turn would undo the mode.
    Pending take() noexcept
    {
      Pending p;
      if(const auto m = mode.exchange(-1); m >= 0)
        p.mode = m > 0;
      if(const auto v = value.exchange(none); v != none)
        p.value = std::bit_cast<double>(v);
      return p;
    }
  };
  struct Control
  {
    std::size_t index{};
    CameraControlBackend::Control info;
    CameraControlBackend::State state;
    Wanted wanted;
    clock::time_point confirm_until{};
    int refused{};
    ossia::net::parameter_base* param{};
    ossia::net::parameter_base* auto_param{};

    bool hasAuto() const noexcept { return !info.auto_name.empty(); }
  };

  std::unique_ptr<CameraControlBackend> backend;
  std::function<void()> onOpened;

  // Filled once, before `opened`; its parameters, before `published`.
  std::vector<Control> controls;
  std::vector<Request> requests;
  std::atomic_bool opened{};
  std::atomic_bool published{};

  static constexpr auto never = clock::time_point::min();
  std::atomic_bool running{true};
  std::atomic_bool dirty{};
  std::atomic<clock::time_point> restarted{never};
  moodycamel::LightweightSemaphore wake;

  // For those who wait for the thread to have looked for the camera, or ended
  std::mutex mutex;
  std::condition_variable cv;
  bool looked{};
  bool finished{};

  // Held while the parameters and onOpened are used: stop() goes through it.
  std::mutex publish_mutex;

  // Only used by the thread
  clock::time_point enforce_until{};
  clock::time_point next_poll{};
  bool lost{};
  std::optional<clock::time_point> failing_since;
  clock::time_point next_open{};

  void load();
  bool reopen(clock::time_point now);
  void run();
  void step(clock::time_point now);
  std::optional<CameraControlBackend::State> read(const Control& c);
  bool set(const Control& c, double value, bool automatic);
  void write(Control& c, const Pending& p, clock::time_point now);
  void refresh(clock::time_point now, bool enforce);
  void pollBefore(clock::time_point t);
  void publish(Control& c);
};

CameraControls::CameraControls(
    std::unique_ptr<CameraControlBackend> backend, bool threaded,
    std::function<void()> onOpened)
    : m_worker{std::make_shared<Worker>()}
{
  m_worker->backend = std::move(backend);
  m_worker->onOpened = std::move(onOpened);
  if(threaded)
    m_thread = std::thread{[w = m_worker] { w->run(); }};
  else
    m_worker->load();
}

CameraControls::~CameraControls()
{
  stop();
}

bool CameraControls::waitOpened(std::chrono::milliseconds timeout)
{
  auto& w = *m_worker;
  std::unique_lock lock{w.mutex};
  w.cv.wait_for(lock, timeout, [&] { return w.looked; });
  return w.opened;
}

void CameraControls::Worker::load()
{
  auto found = backend->open();
  for(std::size_t i = 0; i < found.size(); i++)
  {
    auto state = backend->get(i);
    if(!state || !(found[i].min <= found[i].max))
      continue;
    Control c;
    c.index = i;
    c.info = std::move(found[i]);
    c.state = *state;
    controls.push_back(std::move(c));
  }
  requests = std::vector<Request>(controls.size());
  opened = !controls.empty();
  {
    std::lock_guard lock{mutex};
    looked = true;
  }
  cv.notify_all();

  if(opened && onOpened)
  {
    std::lock_guard lock{publish_mutex};
    if(running)
      onOpened();
  }
}

bool CameraControls::Worker::reopen(clock::time_point now)
{
  if(now < next_open || (opened && !published))
    return false;
  next_open = now + poll_interval;

  backend->close();
  if(!opened)
  {
    load();
    return opened;
  }

  const auto found = backend->open();
  lost = true;
  for(auto& c : controls)
  {
    const auto it = std::find_if(found.begin(), found.end(), [&](const auto& f) {
      return f.name == c.info.name;
    });
    c.index = it != found.end() ? std::size_t(it - found.begin()) : absent;
    c.refused = 0;
    if(auto s = read(c))
    {
      lost = false;
      c.state = *s;
      publish(c);
    }
  }
  if(lost)
    return false;

  qDebug() << "Camera controls: the device answers again";
  enforce_until = std::max(enforce_until, now + enforce_duration);
  return true;
}

bool CameraControls::setup(ossia::net::node_base& root)
{
  auto& w = *m_worker;
  if(!w.opened || w.published)
    return false;

  for(auto& c : w.controls)
  {
    const std::string base = CameraControlNames::root;
    auto& node = ossia::net::create_node(root, base + c.info.name);
    c.param = node.create_parameter(
        c.info.is_float ? ossia::val_type::FLOAT : ossia::val_type::INT);
    if(c.param)
    {
      if(c.info.is_float)
        c.param->set_domain(ossia::make_domain(float(c.info.min), float(c.info.max)));
      else
        c.param->set_domain(
            ossia::make_domain(int(std::lround(c.info.min)), int(std::lround(c.info.max))));
    }

    if(c.hasAuto())
    {
      auto& auto_node = ossia::net::create_node(root, base + c.info.auto_name);
      c.auto_param = auto_node.create_parameter(ossia::val_type::BOOL);
    }
    w.publish(c);
  }
  w.published = true;
  return true;
}

bool CameraControls::push(const ossia::net::parameter_base& param, const ossia::value& v)
{
  auto& w = *m_worker;
  if(!w.published || !w.running)
    return false;

  for(std::size_t i = 0; i < w.controls.size(); i++)
  {
    const auto& c = w.controls[i];
    if(&param != c.param && &param != c.auto_param)
      continue;

    if(&param == c.param)
    {
      const double x = ossia::convert<double>(v);
      if(!ossia::safe_isfinite(x))
      {
        w.requests[i].refused = true;
        if(!w.dirty.exchange(true))
          w.wake.signal();
        return false;
      }
      w.requests[i].value = std::bit_cast<uint64_t>(x);
    }
    else
    {
      w.requests[i].mode = ossia::convert<bool>(v);
    }
    if(!w.dirty.exchange(true))
      w.wake.signal();
    return true;
  }
  return false;
}

void CameraControls::streamStarted()
{
  auto& w = *m_worker;
  w.restarted = clock::now();
  w.wake.signal();
}

void CameraControls::stop()
{
  auto& w = *m_worker;
  w.running = false;
  w.wake.signal();
  {
    std::lock_guard lock{w.publish_mutex};
  }
  if(std::exchange(m_stopped, true))
    return;

  if(m_thread.joinable())
  {
    std::unique_lock lock{w.mutex};
    const bool finished = w.cv.wait_for(lock, stop_timeout, [&] { return w.finished; });
    lock.unlock();
    if(finished)
    {
      m_thread.join();
    }
    else
    {
      m_thread.detach();
    }
  }
  else
  {
    w.backend->close();
  }
}

void CameraControls::Worker::run()
{
  load();
  for(;;)
  {
    if(const auto left = std::chrono::ceil<std::chrono::microseconds>(next_poll - clock::now());
       left.count() > 0)
      wake.wait(left.count());
    if(!running)
      break;
    step(clock::now());
  }
  backend->close();
  {
    std::lock_guard lock{mutex};
    finished = true;
  }
  cv.notify_all();
}

void CameraControls::step(clock::time_point now)
{
  m_worker->step(now);
}

void CameraControls::Worker::step(clock::time_point now)
{
  thread_local std::vector<std::pair<Control*, Pending>> writes;
  writes.clear();
  if(dirty.exchange(false))
    for(std::size_t i = 0; i < controls.size(); i++)
    {
      const bool refused = requests[i].refused.exchange(false);
      if(const auto p = requests[i].take(); p.value || p.mode)
        writes.emplace_back(&controls[i], p);
      else if(refused)
        publish(controls[i]);
    }

  const auto at = restarted.exchange(never);
  const bool started = at != never;
  if(started)
  {
    enforce_until = at + enforce_duration;
    next_poll = at;
  }
  bool enforce = now < enforce_until;
  const bool poll = now >= next_poll;
  if(poll)
    next_poll = now + (enforce ? enforce_interval : poll_interval);

  if(started)
  {
    failing_since.reset();
    next_open = now;
    for(auto& c : controls)
      c.refused = 0;
  }
  if(opened ? lost && (enforce || !writes.empty()) : started)
    enforce |= reopen(now);

  for(auto& [c, p] : writes)
    write(*c, p, now);
  if(poll && !lost && published)
    refresh(now, enforce);
}

std::optional<CameraControlBackend::State>
CameraControls::Worker::read(const Control& c)
{
  if(c.index == absent)
    return std::nullopt;
  auto s = backend->get(c.index);
  if(s)
    failing_since.reset();
  return s;
}

bool CameraControls::Worker::set(const Control& c, double value, bool automatic)
{
  return c.index != absent && backend->set(c.index, value, automatic);
}

void CameraControls::Worker::write(
    Control& c, const Pending& p, clock::time_point now)
{
  // A value alone sets manual mode. Asking for auto wins over a value of the
  // same turn, whichever came first: their order is not the sender's choice.
  const bool automatic = p.mode.value_or(false);
  const bool useValue = p.value && !automatic;

  double value{};
  bool ok{};
  std::optional<CameraControlBackend::State> s;
  for(int attempt = 0; attempt < 2; attempt++)
  {
    if(!useValue)
      if(auto current = read(c))
        c.state = *current;
    value = useValue ? *p.value : c.state.value;
    ok = set(c, value, automatic);
    s = read(c);
    if(ok || s || !reopen(now))
      break;
  }

  if(s)
    c.state = *s;
  publish(c);

  if(!ok)
  {
    qWarning() << "Camera control" << c.info.name.c_str() << ": could not set" << value;
    return;
  }
  c.wanted = {true, backend->rounded(c.index, value), automatic, {}};
  c.refused = 0;
  c.confirm_until = now + confirm_duration;
  pollBefore(now + enforce_interval);
}

void CameraControls::Worker::pollBefore(clock::time_point t)
{
  next_poll = std::min(next_poll, t);
}

bool CameraControls::needsReapply(
    const Wanted& w, CameraControlBackend::State read, bool hasAuto) noexcept
{
  if(!w.written)
    return false;
  if(hasAuto && read.automatic != w.automatic)
    return true;
  return !w.automatic && read.value != w.value && read.value != w.instead;
}

void CameraControls::Worker::refresh(clock::time_point now, bool enforce)
{
  int reads = 0, failures = 0;
  bool confirming = false;
  for(auto& c : controls)
  {
    const bool hasAuto = c.hasAuto();
    const bool confirm = now < c.confirm_until;
    confirming |= confirm;
    if(!(c.state.automatic && hasAuto) && !(enforce && c.wanted.written) && !confirm)
      continue;

    reads++;
    auto s = read(c);
    if(!s)
    {
      failures++;
      continue;
    }

    auto& w = c.wanted;
    if(enforce && c.refused < max_reapply && needsReapply(w, *s, hasAuto))
    {
      qDebug() << "Camera control" << c.info.name.c_str() << ": reset to" << s->value
               << "by the device, set again";
      const bool ok = set(c, w.value, w.automatic);
      const auto r = read(c);
      if(ok && r && (r->value != s->value || r->automatic != s->automatic))
      {
        if(r->value != s->value)
          w.instead = r->value;
        c.refused = 0;
      }
      else if(++c.refused == max_reapply)
      {
        qWarning() << "Camera control" << c.info.name.c_str() << ": the device keeps"
                   << s->value << "instead of" << w.value;
      }
      if(r)
        s = r;
    }

    if(s->value != c.state.value || s->automatic != c.state.automatic)
    {
      c.state = *s;
      publish(c);
    }
  }

  if(confirming)
    pollBefore(now + enforce_interval);

  if(reads > 0 && failures == reads)
  {
    if(!failing_since)
      failing_since = now;
    else if(now - *failing_since >= lost_after)
    {
      lost = true;
      qWarning() << "Camera controls: the device no longer answers";
    }
  }
}

void CameraControls::Worker::publish(Control& c)
{
  std::lock_guard lock{publish_mutex};
  if(!running)
    return;
  if(c.param)
  {
    if(c.info.is_float)
      c.param->set_value(float(c.state.value));
    else
      c.param->set_value(int(std::lround(c.state.value)));
  }
  if(c.auto_param)
    c.auto_param->set_value(c.state.automatic);
}

#if !defined(_WIN32)
std::shared_ptr<CameraControls>
make_camera_controls(const CameraSettings&, std::function<void()>)
{
  return {};
}
#endif
}
