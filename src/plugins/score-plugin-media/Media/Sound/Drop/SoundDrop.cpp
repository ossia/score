#include "SoundDrop.hpp"

#include <Process/Drop/TakeDrop.hpp>

#include <Audio/Settings/Model.hpp>
#include <Media/AudioProbe.hpp>
#include <Media/Commands/ChangeAudioFile.hpp>
#include <Media/Sound/SoundModel.hpp>

#include <score/application/GUIApplicationContext.hpp>

#include <QFileInfo>
#include <QMimeData>
#include <QUrl>

#include <optional>

namespace Media
{
namespace Sound
{
namespace
{
std::optional<ossia::audio_stretch_mode> stretch_mode(halp::clip_stretch s) noexcept
{
  switch(s)
  {
    case halp::clip_stretch::none:
      return ossia::audio_stretch_mode::None;
    case halp::clip_stretch::repitch:
      return ossia::audio_stretch_mode::Repitch;
    case halp::clip_stretch::repitch_fast:
      return ossia::audio_stretch_mode::RepitchFastestQ;
    case halp::clip_stretch::timestretch:
      return ossia::audio_stretch_mode::RubberBandStandard;
    case halp::clip_stretch::timestretch_percussive:
      return ossia::audio_stretch_mode::RubberBandPercussive;
    case halp::clip_stretch::automatic:
    default:
      return std::nullopt;
  }
}

//! The mode the drop asks for `file`.
std::optional<ossia::audio_stretch_mode> requested_mode(
    const std::vector<Process::clip_file_metadata>& meta, const QString& file)
{
  if(const auto* m = Process::find_clip_metadata(meta, file.toStdString()))
    if(auto mode = stretch_mode(m->stretch))
      return ossia::effective_stretch_mode(*mode);
  return std::nullopt;
}
}

DroppedAudioFiles::DroppedAudioFiles(
    const score::DocumentContext& ctx, const QMimeData& mime)
{
  const auto& urls = mime.urls();
  const auto& settings = ctx.app.settings<Audio::Settings::Model>();
  files.reserve(urls.size());
  for(const auto& url : urls)
  {
    QString filename = url.toLocalFile();
    if(!(AudioFile::isSupported(QFile{filename})
         || AudioFile::isSupportedVideo(QFile{filename})))
      continue;

    const auto info = probe(filename);
    if(!info || info->channels <= 0 || info->fileLength <= 0)
      continue;

    const auto dur = info->timelineDuration(
        settings.getPreferStoredTempo(), settings.getPreferFilenameTempo());
    files.emplace_back(filename, dur);
    maxDuration = std::max(maxDuration, dur);
  }
}

TimeVal DroppedAudioFiles::dropMaxDuration() const
{
  return maxDuration;
}

QSet<QString> DropHandler::mimeTypes() const noexcept
{
  return {}; // TODO
}

QSet<QString> DropHandler::fileExtensions() const noexcept
{
  // The sound of video files too, as AudioFile::isSupportedVideo: where a
  // video handler takes them, it supersedes this one.
  return {"wav", "mp3", "m4a", "ogg", "flac", "aif",  "aiff", "aifc", "caf",
          "w64", "ape", "wv",  "wma", "aac",  "opus", "ac3",  "dts",  "dtshd",
          "mkv", "mov", "mp4", "h264", "avi", "hap", "mpg", "mpeg", "imf",
          "mxf", "mts", "m2ts", "mj2", "webm", "y4m", "nut", "ts"};
}

UuidKey<Process::ProcessModel> DropHandler::processKey() const noexcept
{
  return Metadata<ConcreteKey_k, Sound::ProcessModel>::get();
}

void DropHandler::dropCustom(
    std::vector<ProcessDrop>& vec, const QMimeData& mime,
    const score::DocumentContext& ctx) const noexcept
{
  DroppedAudioFiles drop{ctx, mime};
  if(!drop.valid())
    return;

  // An explicit drag preference overrides the automatic stretch mode,
  // not a sampler region carried by the file.
  const auto meta = Process::clip_metadata_of(mime);

  for(auto&& file : drop.files)
  {
    Process::ProcessDropHandler::ProcessDrop p;
    p.creation.key = Metadata<ConcreteKey_k, Sound::ProcessModel>::get();
    p.creation.prettyName = QFileInfo{file.first}.baseName();
    p.duration = file.second;
    p.knowsLoop = true;

    // A file asked to play unstretched lasts as long as it was recorded,
    // whatever tempo it says it is at.
    const auto mode = requested_mode(meta, file.first);
    if(mode == ossia::audio_stretch_mode::None)
      if(const auto info = probe(file.first); info && info->fileRate > 0)
        p.duration = TimeVal::fromMsecs(
            1000. * (double(info->importFrames()) / info->fileRate));

    p.setup = [f = score::relativizeFilePath(file.first, ctx), mode,
               &ctx](Process::ProcessModel& m, score::Dispatcher& disp) {
      auto& proc = static_cast<Sound::ProcessModel&>(m);
      disp.submit(new Media::ChangeAudioFile{proc, f, ctx, mode});
    };
    vec.push_back(std::move(p));
  }

  return;
}

}
}
