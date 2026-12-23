#include "ChangeAudioFile.hpp"

#include <Process/TimeValueSerialization.hpp>

#include <Scenario/Commands/Interval/ResizeInterval.hpp>
#include <Scenario/Commands/Scenario/Displacement/MoveEventMeta.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>
#include <Scenario/Process/ScenarioInterface.hpp>

#include <Media/Sound/SoundModel.hpp>

#include <score/application/GUIApplicationContext.hpp>
#include <score/command/CommandData.hpp>
#include <score/document/DocumentContext.hpp>
#include <score/document/DocumentInterface.hpp>
#include <score/model/path/PathSerialization.hpp>
#include <score/tools/FilePath.hpp>

#include <QFileInfo>

#include <memory>

namespace Media
{
namespace
{
bool sameSoundFile(const Sound::ProcessModel& model, const QString& file)
{
  const auto current = model.userFilePath();
  if(current == file)
    return true;
  if(current.isEmpty() || file.isEmpty())
    return false;

  const auto& ctx = score::IDocument::documentContext(model);
  const auto path = QFileInfo{score::locateFilePath(current, ctx)}.canonicalFilePath();
  return !path.isEmpty()
         && path == QFileInfo{score::locateFilePath(file, ctx)}.canonicalFilePath();
}

void writePlayback(DataStreamInput& s, const Sound::PlaybackState& state)
{
  s << state.path << state.stream << state.tempo << int(state.mode) << state.loops
    << state.length << state.offset << state.upmix;
}

void readPlayback(DataStreamOutput& s, Sound::PlaybackState& state)
{
  int mode{};
  s >> state.path >> state.stream >> state.tempo >> mode >> state.loops >> state.length
      >> state.offset >> state.upmix;
  state.mode = ossia::audio_stretch_mode(mode);
}
}

ChangeAudioFile::ChangeAudioFile(
    const Sound::ProcessModel& model, const QString& text,
    const score::DocumentContext& ctx, std::optional<ossia::audio_stretch_mode> mode)
    : m_model{model}
    , m_old{model.playbackState()}
{
  auto imported = model.importFile(text, mode);
  if(imported.duration <= TimeVal::zero())
    return;
  m_new = std::move(imported.playback);

  // Never resize the base interval or change the length of sibling processes.
  auto* itv = qobject_cast<Scenario::IntervalModel*>(model.parent());
  if(!itv || itv->processes.size() != 1 || !itv->parent())
    return;
  if(qobject_cast<Scenario::ScenarioDocumentModel*>(itv->parent()->parent()))
    return;

  m_resizeInterval = ctx.app.interfaces<Scenario::IntervalResizerList>().make(
      *itv, imported.duration);
}

ChangeAudioFile::~ChangeAudioFile()
{
  delete m_resizeInterval;
}

void ChangeAudioFile::undo(const score::DocumentContext& ctx) const
{
  if(m_new.path.isEmpty())
    return;

  if(m_resizeInterval)
  {
    // Undo may reconstruct the process, or do nothing for a rejected resize.
    m_resizeInterval->undo(ctx);
    m_model.unsafePath().resetCache();
  }

  auto& sound = m_model.find(ctx);
  if(sound.playbackState() != m_old)
    sound.applyPlayback(m_old);
}

void ChangeAudioFile::redo(const score::DocumentContext& ctx) const
{
  if(m_resizeInterval)
    m_resizeInterval->redo(ctx);
  if(!m_new.path.isEmpty())
    m_model.find(ctx).applyPlayback(m_new);
}

void ChangeAudioFile::serializeImpl(DataStreamInput& s) const
{
  score::CommandData resize;
  if(m_resizeInterval)
    resize = score::CommandData{*m_resizeInterval};
  s << m_model << resize;
  writePlayback(s, m_old);
  writePlayback(s, m_new);
}

void ChangeAudioFile::deserializeImpl(DataStreamOutput& s)
{
  score::CommandData resize;
  s >> m_model >> resize;
  readPlayback(s, m_old);
  readPlayback(s, m_new);
  if(!resize.data.isEmpty())
    m_resizeInterval = score::AppContext().instantiateUndoCommand(resize);
}

SetSoundFile* SetSoundFile::make(const Sound::ProcessModel& model, QString file)
{
  auto cmd = std::make_unique<SetSoundFile>(model, std::move(file));
  return cmd->m_new.path == cmd->m_old.path ? nullptr : cmd.release();
}

SetSoundFile::SetSoundFile(const Sound::ProcessModel& model, QString file)
    : m_model{model}
    , m_old{model.playbackState()}
    , m_new{sameSoundFile(model, file) ? m_old : model.importFile(file).playback}
{
}

void SetSoundFile::undo(const score::DocumentContext& ctx) const
{
  if(m_new.path != m_old.path)
    m_model.find(ctx).applyPlayback(m_old);
}

void SetSoundFile::redo(const score::DocumentContext& ctx) const
{
  if(m_new.path != m_old.path)
    m_model.find(ctx).applyPlayback(m_new);
}

void SetSoundFile::serializeImpl(DataStreamInput& s) const
{
  s << m_model;
  writePlayback(s, m_old);
  writePlayback(s, m_new);
}

void SetSoundFile::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model;
  readPlayback(s, m_old);
  readPlayback(s, m_new);
}

RelocateAudioFile::RelocateAudioFile(const Sound::ProcessModel& model, QString newPath)
    : m_model{model}
    , m_old{model.userFilePath()}
    , m_new{std::move(newPath)}
    , m_stream{model.stream()}
{
}

void RelocateAudioFile::undo(const score::DocumentContext& ctx) const
{
  m_model.find(ctx).setFileForced(m_old, m_stream);
}

void RelocateAudioFile::redo(const score::DocumentContext& ctx) const
{
  m_model.find(ctx).setFileForced(m_new, m_stream);
}

void RelocateAudioFile::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_old << m_new << m_stream;
}

void RelocateAudioFile::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_old >> m_new >> m_stream;
}

LoadProcessedAudioFile::LoadProcessedAudioFile(
    const Sound::ProcessModel& model, const QString& text)
    : m_model{model}
    , m_new{text}
{
  m_old = model.file()->originalFile();
}

void LoadProcessedAudioFile::undo(const score::DocumentContext& ctx) const
{
  auto& snd = m_model.find(ctx);
  snd.setFileForced(m_old);
}

void LoadProcessedAudioFile::redo(const score::DocumentContext& ctx) const
{
  auto& snd = m_model.find(ctx);
  snd.setFileForced(m_new);
}

void LoadProcessedAudioFile::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_old << m_new;
}

void LoadProcessedAudioFile::deserializeImpl(DataStreamOutput& s)
{
  score::CommandData b;
  s >> m_model >> m_old >> m_new;
}
}
