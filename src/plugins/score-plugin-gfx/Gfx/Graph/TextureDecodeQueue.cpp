#include <Gfx/Graph/DdsDecoder.hpp>
#include <Gfx/Graph/TextureDecodeQueue.hpp>
#include <Gfx/Graph/TextureLoader.hpp>

#include <score/tools/SystemMemory.hpp>
#include <score/tools/ThreadPool.hpp>

#include <ossia/detail/hash.hpp>
#include <ossia/detail/hash_map.hpp>

#include <QByteArray>
#include <QString>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string_view>
#include <vector>

namespace score::gfx
{
namespace
{
// A parameter of the source's media type, which goes wherever the source does.
// The loaders add theirs too.
constexpr std::string_view inverted_green = ";green=inverted";
}

QImage decodeTexture(const ossia::texture_source& source)
{
  const std::string_view type = source.mime_type;
  const bool invert = type.ends_with(inverted_green);
  const std::string_view hint = type.substr(0, type.find(';'));
  std::optional<DecodedImage> decoded;
  try
  {
    if(source.embedded_data && !source.embedded_data->empty())
      decoded = decodeImageFromMemory(
          QByteArray::fromRawData(
              reinterpret_cast<const char*>(source.embedded_data->data()),
              qsizetype(source.embedded_data->size())),
          QString::fromUtf8(hint.data(), qsizetype(hint.size())));
    else if(!source.file_path.empty())
      decoded = decodeImageFromPath(QString::fromStdString(source.file_path));
  }
  catch(const std::bad_alloc&)
  {
  }
  if(!decoded)
    return {};
  QImage image = std::move(decoded->image);
  if(invert)
  {
    for(int y = 0; y < image.height(); y++)
    {
      uchar* line = image.scanLine(y);
      for(int x = 0; x < image.width(); x++)
        line[4 * x + 1] = uchar(255 - line[4 * x + 1]);
    }
  }
  return image;
}

namespace
{
class DecodeQueue : public std::enable_shared_from_this<DecodeQueue>
{
public:
  void add(const ossia::texture_source* key)
  {
    auto job = std::make_shared<Job>();
    job->source = *key;
    std::vector<QImage> unused; // freed out of the lock
    std::lock_guard lock{m_mutex};
    m_jobs[key] = job;
    m_pending.push_back(std::move(job));
    if(m_bytes >= m_budget)
      unused = evict();
    startWorkers();
  }

  std::optional<QImage> take(const ossia::texture_source* key)
  {
    std::unique_lock lock{m_mutex};
    auto job = remove(key);
    if(!job)
      return std::nullopt;
    if(job->state == State::Pending)
    {
      job->state = State::Gone;
      lock.unlock();
      QImage image = decodeTexture(job->source);
      lock.lock();
      m_bytes += std::size_t(image.sizeInBytes());
      return counted(std::move(image));
    }
    m_done.wait(lock, [&] { return job->state == State::Done; });
    return counted(std::move(job->image));
  }

  std::size_t bytes()
  {
    std::lock_guard lock{m_mutex};
    return m_bytes;
  }

  void setLimit(std::size_t bytes, std::chrono::milliseconds unused)
  {
    std::lock_guard lock{m_mutex};
    m_budget = bytes;
    m_unused = unused;
    startWorkers();
  }

  void drop(const ossia::texture_source* key)
  {
    std::shared_ptr<Job> job; // freed out of the lock
    std::lock_guard lock{m_mutex};
    job = remove(key);
    if(!job)
      return;
    if(job->state == State::Done)
      m_bytes -= std::size_t(job->image.sizeInBytes());
    job->state = State::Gone;
    startWorkers();
  }

private:
  enum class State : uint8_t
  {
    Pending,
    Running,
    Done,
    Gone
  };
  struct Job
  {
    ossia::texture_source source;
    QImage image;
    std::chrono::steady_clock::time_point done;
    State state{State::Pending};
  };

  // Pixels that were taken: they stop to count when the last copy is freed.
  struct Counted
  {
    QImage image;
    std::shared_ptr<DecodeQueue> queue;
  };

  QImage counted(QImage image)
  {
    if(image.isNull())
      return image;
    auto* c = new Counted{std::move(image), shared_from_this()};
    return QImage{
        c->image.bits(),
        c->image.width(),
        c->image.height(),
        c->image.bytesPerLine(),
        c->image.format(),
        [](void* p) {
      const std::unique_ptr<Counted> c{static_cast<Counted*>(p)};
      const auto bytes = std::size_t(c->image.sizeInBytes());
      c->image = {};
      std::lock_guard lock{c->queue->m_mutex};
      c->queue->m_bytes -= bytes;
      c->queue->startWorkers();
    },
        c};
  }

  // A scene that is loaded and not shown would keep the place for ever. Its
  // images are decoded when they are taken, if they are.
  std::vector<QImage> evict()
  {
    std::vector<QImage> images;
    const auto now = std::chrono::steady_clock::now();
    for(auto& [key, job] : m_jobs)
    {
      if(job->state != State::Done || now - job->done < m_unused)
        continue;
      m_bytes -= std::size_t(job->image.sizeInBytes());
      images.push_back(std::move(job->image));
      job->image = {};
      job->state = State::Pending;
    }
    return images;
  }

  std::shared_ptr<Job> remove(const ossia::texture_source* key)
  {
    auto it = m_jobs.find(key);
    if(it == m_jobs.end())
      return {};
    auto job = std::move(it->second);
    m_jobs.erase(it);
    return job;
  }

  void startWorkers()
  {
    static constexpr int max_workers = 4;
    while(m_workers < max_workers && std::size_t(m_workers) < m_pending.size()
          && m_bytes < m_budget)
    {
      ++m_workers;
      post();
    }
  }

  // One image per task, then back to the end of the pool's queue: the other
  // long jobs do not wait for a whole scene.
  void post()
  {
    TaskPool::longTasks().post([self = shared_from_this()] { self->work(); });
  }

  void work()
  {
    std::shared_ptr<Job> job;
    {
      std::lock_guard lock{m_mutex};
      while(!m_pending.empty() && m_pending.front()->state != State::Pending)
        m_pending.pop_front();
      if(m_pending.empty() || m_bytes >= m_budget)
      {
        --m_workers;
        return;
      }
      job = std::move(m_pending.front());
      m_pending.pop_front();
      job->state = State::Running;
    }

    QImage image = decodeTexture(job->source);
    {
      std::lock_guard lock{m_mutex};
      if(job->state == State::Running)
      {
        m_bytes += std::size_t(image.sizeInBytes());
        job->image = std::move(image);
        job->done = std::chrono::steady_clock::now();
        job->state = State::Done;
      }
    }
    m_done.notify_all();
    post();
  }

  std::mutex m_mutex;
  std::condition_variable m_done;
  ossia::hash_map<const ossia::texture_source*, std::shared_ptr<Job>> m_jobs;
  std::deque<std::shared_ptr<Job>> m_pending;
  std::size_t m_bytes{};
  std::size_t m_budget = [] {
    const uint64_t memory = score::physicalMemory();
    return std::size_t(memory > 0 ? memory / 8 : uint64_t(1) << 30);
  }();
  std::chrono::milliseconds m_unused{10000};
  int m_workers{};
};

const std::shared_ptr<DecodeQueue>& decodeQueue()
{
  static const auto queue = std::make_shared<DecodeQueue>();
  return queue;
}

bool isDdsSource(const ossia::texture_source& source)
{
  if(source.embedded_data && !source.embedded_data->empty())
    return isDds(source.embedded_data->data(), source.embedded_data->size());
  return QString::fromStdString(source.file_path)
      .endsWith(QLatin1String(".dds"), Qt::CaseInsensitive);
}
}

std::shared_ptr<const ossia::texture_source>
decodeTextureAhead(ossia::texture_source source)
{
  if(!isDdsSource(source))
    return std::make_shared<const ossia::texture_source>(std::move(source));

  const auto& queue = decodeQueue();
  std::shared_ptr<const ossia::texture_source> shared{
      new ossia::texture_source(std::move(source)),
      [queue](const ossia::texture_source* s) {
    queue->drop(s);
    delete s;
  }};
  queue->add(shared.get());
  return shared;
}

std::shared_ptr<const ossia::texture_source>
invertGreen(const ossia::texture_source& source)
{
  auto inverted = source;
  inverted.mime_type += inverted_green;
  if(inverted.content_hash != 0)
    ossia::hash_combine(inverted.content_hash, uint64_t(inverted_green.size()));
  dropDecodedTexture(source);
  return decodeTextureAhead(std::move(inverted));
}

std::optional<QImage> takeDecodedTexture(const ossia::texture_source& source)
{
  return decodeQueue()->take(&source);
}

std::size_t decodedTextureBytes()
{
  return decodeQueue()->bytes();
}

void setDecodedTextureLimit(std::size_t bytes, std::chrono::milliseconds unused)
{
  decodeQueue()->setLimit(bytes, unused);
}

void dropDecodedTexture(const ossia::texture_source& source)
{
  decodeQueue()->drop(&source);
}
}
