#include "Process.hpp"

#include <Process/Dataflow/Port.hpp>
#include <Process/Dataflow/WidgetInlets.hpp>

#include <Gfx/TexturePort.hpp>

#include <score/application/ApplicationComponents.hpp>

#include <Threedim/RayReconstruction/RayReconstructionNode.hpp>
#include <Threedim/RayReconstruction/RayReconstructionSetup.hpp>

#include <wobjectimpl.h>

W_OBJECT_IMPL(Gfx::RayReconstruction::Model)
namespace Gfx::RayReconstruction
{
Model::Model(
    const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent)
    : Process::ProcessModel{duration, id, "gfxProcess", parent}
{
  metadata().setInstanceName(*this);
  init();
}

Model::~Model() = default;

void Model::init()
{
  if(m_inlets.empty() && m_outlets.empty())
  {
    m_outlets.push_back(new TextureOutlet{"Texture Out", Id<Process::Port>(0), this});
    int id = 0;
    for(const char* name : score::gfx::RayReconstructionNode::inputNames)
      m_inlets.push_back(new TextureInlet{name, Id<Process::Port>(id++), this});
  }

  // The controls come after the cabled inputs, in the order of the node's
  // ports. A document saved before they existed gets them here.
  using Node = score::gfx::RayReconstructionNode;
  using score::gfx::rr::Projection;
  if(m_inlets.size() == std::size_t(Node::ProjectionControl))
  {
    std::vector<std::pair<QString, ossia::value>> projections{
        {tr("Camera"), int(Projection::Perspective)},
        {tr("Dome master (fisheye)"), int(Projection::DomeMaster)},
        {tr("Equirectangular (360 x 180)"), int(Projection::Equirectangular)},
    };
    m_inlets.push_back(new Process::ComboBox{
        std::move(projections), int(Projection::Perspective), tr("Projection"),
        Id<Process::Port>(Node::ProjectionControl), this});
  }
  if(m_inlets.size() == std::size_t(Node::ResetControl))
    m_inlets.push_back(new Process::ImpulseButton{
        tr("Reset"), Id<Process::Port>(Node::ResetControl), this});
}

QString Model::prettyName() const noexcept
{
  return tr("Ray Reconstruction (DLSS)");
}
}

template <>
void DataStreamReader::read(const Gfx::RayReconstruction::Model& proc)
{
  readPorts(*this, proc.m_inlets, proc.m_outlets);
  insertDelimiter();
}

template <>
void DataStreamWriter::write(Gfx::RayReconstruction::Model& proc)
{
  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
  checkDelimiter();
}

template <>
void JSONReader::read(const Gfx::RayReconstruction::Model& proc)
{
  readPorts(*this, proc.m_inlets, proc.m_outlets);
}

template <>
void JSONWriter::write(Gfx::RayReconstruction::Model& proc)
{
  writePorts(
      *this, components.interfaces<Process::PortFactoryList>(), proc.m_inlets,
      proc.m_outlets, &proc);
}
