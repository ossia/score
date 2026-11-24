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
#include <score/model/path/PathSerialization.hpp>
#include <score/tools/FilePath.hpp>

namespace Media
{
ChangeAudioFile::ChangeAudioFile(
    const Sound::ProcessModel& model, const QString& text,
    const score::DocumentContext& ctx)
    : m_model{model}
    , m_new{text}
{
  m_old = model.file()->originalFile();
  m_oldloop = model.loopDuration();
  if(auto p = qobject_cast<Scenario::IntervalModel*>(model.parent()))
  {
    m_olddur = p->duration.defaultDuration();
  }

  m_newdur = AudioDecoder::find_info(score::locateFilePath(m_new, ctx))
                 .value_or(AudioInfo{})
                 .duration();

  if(auto itv = qobject_cast<Scenario::IntervalModel*>(model.parent()))
  {
    if(itv->processes.size() == 1)
    {
      // We don't want the auto resize behaviour in the top scenario as it can be pretty
      // confusing
      if(auto p = itv->parent())

        if(auto base = qobject_cast<Scenario::ScenarioDocumentModel*>(p->parent());
           !base)
        {
          if(auto fact = ctx.app.interfaces<Scenario::IntervalResizerList>().find(*itv))
          {
            m_resizeInterval = fact->make(*itv, m_newdur);
          }
        }
    }
  }
}

ChangeAudioFile::~ChangeAudioFile()
{
  delete m_resizeInterval;
}

void ChangeAudioFile::undo(const score::DocumentContext& ctx) const
{
  if(m_newdur != TimeVal::zero())
  {
    // Note: this is not symmetric with undo because resizeinterval does reload
    // the process entirely anyways
    auto& snd = m_model.find(ctx);
    if(m_resizeInterval)
    {
      m_resizeInterval->undo(ctx);
    }
    else
    {
      snd.setFile(m_old);
      snd.setLoopDuration(m_olddur);
    }
  }
}

void ChangeAudioFile::redo(const score::DocumentContext& ctx) const
{
  if(m_newdur != TimeVal::zero())
  {
    auto& snd = m_model.find(ctx);
    snd.setFile(m_new);
    if(m_resizeInterval)
      m_resizeInterval->redo(ctx);
    snd.setLoopDuration(m_newdur);
  }
}

void ChangeAudioFile::serializeImpl(DataStreamInput& s) const
{
  score::CommandData b;
  if(m_resizeInterval)
    b = score::CommandData{*m_resizeInterval};
  s << m_model << m_old << m_new << m_olddur << m_newdur << m_oldloop << b;
}

void ChangeAudioFile::deserializeImpl(DataStreamOutput& s)
{
  score::CommandData b;
  s >> m_model >> m_old >> m_new >> m_olddur >> m_newdur >> m_oldloop >> b;
  if(!b.data.isEmpty())
  {
    m_resizeInterval = score::AppContext().instantiateUndoCommand(b);
  }
}

SetSoundFile::SetSoundFile(const Sound::ProcessModel& model, QString file)
    : m_model{model}
    , m_old{model.userFilePath()}
    , m_new{std::move(file)}
    , m_stream{model.stream()}
    , m_tempo{model.nativeTempo()}
    , m_mode{int(model.stretchMode())}
    , m_loops{model.loops()}
    , m_loopDuration{model.loopDuration()}
{
}

void SetSoundFile::undo(const score::DocumentContext& ctx) const
{
  auto& snd = m_model.find(ctx);
  snd.setFileForced(m_old, m_stream);
  snd.setNativeTempo(m_tempo);
  snd.setStretchMode(ossia::audio_stretch_mode(m_mode));
  snd.setLoops(m_loops);
  snd.setLoopDuration(m_loopDuration);
}

void SetSoundFile::redo(const score::DocumentContext& ctx) const
{
  m_model.find(ctx).setFile(m_new);
}

void SetSoundFile::serializeImpl(DataStreamInput& s) const
{
  s << m_model << m_old << m_new << m_stream << m_tempo << m_mode << m_loops
    << m_loopDuration;
}

void SetSoundFile::deserializeImpl(DataStreamOutput& s)
{
  s >> m_model >> m_old >> m_new >> m_stream >> m_tempo >> m_mode >> m_loops
      >> m_loopDuration;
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
