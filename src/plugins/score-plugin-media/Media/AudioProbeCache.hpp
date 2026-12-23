#pragma once
#include <Media/AudioProbe.hpp>

#include <score_plugin_media_export.h>

class QFileInfo;

namespace Media::detail
{
// The requested spelling carries tempo hints. Its resolved target belongs to
// the generation, not the key, in both the PCM and metadata caches.
struct AudioFileGeneration
{
  QString target;
  qint64 size{};
  qint64 modified{};

  explicit AudioFileGeneration(const QFileInfo& file);
  bool operator==(const AudioFileGeneration&) const = default;
};

struct InvalidatedFile
{
  QString name;
  QString target;

  explicit InvalidatedFile(const QFileInfo& file);
  bool matches(const QString& key, const AudioFileGeneration& generation) const;
};

class SCORE_PLUGIN_MEDIA_TEST_EXPORT ProbeRead
{
public:
  explicit ProbeRead(const QFileInfo& file);

  std::optional<AudioProbe> cached() const;
  void publish(const AudioProbe& info) const;

private:
  quint64 m_ticket{};
  QString m_name;
  AudioFileGeneration m_generation;
};

void invalidateProbes(const InvalidatedFile& file);
}
