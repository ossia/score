// This is an open source non-commercial project. Dear PVS-Studio, please check
// it. PVS-Studio Static Code Analyzer for C, C++ and C#: http://www.viva64.com
#include "ProcessModel.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/PortFactory.hpp>
#include <Process/LoadedName.hpp>

#include <score/application/ApplicationComponents.hpp>
#include <score/serialization/DataStreamVisitor.hpp>
#include <score/serialization/JSONValueVisitor.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <QIODevice>
#include <QString>

namespace YSFX
{
QByteArray readYSFXState(ysfx_t& fx, StateGuard& guard)
{
  QByteArray dat;
  {
    ysfx_state_t* state{};
    {
      StateLock lock{guard};
      state = ysfx_save_state(&fx);
    }
    if(state)
    {
      int64_t sz = state->data_size;
      int64_t sliders = state->slider_count;

      {
        QDataStream stream{&dat, QIODevice::WriteOnly};
        stream << sz << sliders;
        stream << QByteArray((const char*)state->data, sz);
        for(int64_t i = 0; i < sliders; i++)
        {
          stream << state->sliders[i].index;
          stream << state->sliders[i].value;
        }
      }

      ysfx_state_free(state);
    }
  }

  return dat;
}

void loadYSFXState(ysfx_t& fx, StateGuard& guard, const QByteArray& state)
{
  if(state.isEmpty())
    return;

  ysfx_state_t s;
  int64_t sz{};
  int64_t sliders{};
  QByteArray dat{};
  std::vector<ysfx_state_slider_s> sliders_data;

  QDataStream stream{state};
  {
    stream >> sz >> sliders >> dat;
    sliders_data.resize(sliders);

    for(int64_t i = 0; i < sliders; i++)
    {
      stream >> sliders_data[i].index;
      stream >> sliders_data[i].value;
    }
  }

  s.data = (uint8_t*)dat.data();
  s.data_size = sz;
  s.slider_count = sliders;
  s.sliders = sliders_data.data();

  StateLock lock{guard};
  ysfx_load_state(&fx, &s);
}
}

template <>
void DataStreamReader::read(const YSFX::ProcessModel& proc)
{
  m_stream << proc.m_jsfx_path << proc.m_text;
  if(proc.fx)
    m_stream << YSFX::readYSFXState(*proc.fx.get(), *proc.stateGuard);
  else
    m_stream << proc.m_saved_state;

  readPorts(*this, proc.m_inlets, proc.m_outlets);

  insertDelimiter();
}

template <>
void DataStreamWriter::write(YSFX::ProcessModel& proc)
{
  const Process::LoadedName loadedName{proc.metadata()};
  QString script;
  QString text;
  QByteArray dat;
  m_stream >> script >> text >> dat;

  // If we have text content, load from that; otherwise load from file
  if(!text.isEmpty())
  {
    proc.m_jsfx_path = script;
    proc.m_text = text;
    proc.reload();

    // If we also have a file path, we may need to reload from it
    // But for now, we prefer the stored text (live-coded version)
  }
  else
  {
    proc.setInitialScript(script);
  }

  if(proc.fx)
    YSFX::loadYSFXState(*proc.fx.get(), *proc.stateGuard, dat);
  else
    proc.m_saved_state = dat;

  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
  proc.connectSliders();

  checkDelimiter();
}

template <>
void JSONReader::read(const YSFX::ProcessModel& proc)
{
  obj["Script"] = proc.script();
  obj["Text"] = proc.m_text;
  obj["Chunk"] = (proc.fx ? YSFX::readYSFXState(*proc.fx, *proc.stateGuard)
                          : proc.m_saved_state)
                     .toBase64();
  readPorts(*this, proc.m_inlets, proc.m_outlets);
}

template <>
void JSONWriter::write(YSFX::ProcessModel& proc)
{
  const Process::LoadedName loadedName{proc.metadata()};
  auto script = obj["Script"].toString();

  // Read the new fields if they exist
  if(auto it = obj.tryGet("Text"))
    proc.m_text = it->toString();

  // If we have text content, prefer that; otherwise load from file
  if(!proc.m_text.isEmpty())
  {
    proc.m_jsfx_path = script;
    // Trigger a reload from the text
    proc.reload();
  }
  else
  {
    proc.setInitialScript(script);
  }

  auto dat = QByteArray::fromBase64(obj["Chunk"].toByteArray());
  if(proc.fx)
    YSFX::loadYSFXState(*proc.fx.get(), *proc.stateGuard, dat);
  else
    proc.m_saved_state = dat;

  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
  proc.connectSliders();
}
