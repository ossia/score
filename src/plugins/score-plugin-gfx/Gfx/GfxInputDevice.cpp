#include "GfxInputDevice.hpp"

#include <Gfx/Graph/VideoNode.hpp>
#include <Video/ExternalInput.hpp>

#include <ossia/network/generic/generic_node.hpp>

#include <QDebug>

#include <utility>

namespace Gfx
{

void video_texture_input_protocol::start_execution()
{
  m_streams.startExecution();
}

void video_texture_input_protocol::stop_execution()
{
  m_streams.stopExecution();
}

bool video_texture_input_protocol::startStream()
{
  // A stop still waiting for the renderers left the stream open.
  const bool pending = camera_node && camera_node->must_stop.exchange(false);
  m_open = pending && m_closing;
  m_closing = false;
  if(m_open)
    return true;
  m_open = camera->start();
  if(m_open)
    streamStarted();
  else
    qWarning() << "Gfx: could not start the camera input";
  return m_open;
}

bool video_texture_input_protocol::streamOpen() const noexcept
{
  return m_open || (m_closing && camera_node && camera_node->must_stop);
}

void video_texture_input_protocol::stopStream()
{
  const bool wasOpen = std::exchange(m_open, false);
  if(camera_node)
  {
    // avformat_close_input *must* be called after all the frames have
    // been freed ; since rendering may be using an AVFrame in another thread
    // we may have to wait until rendering has entirely stopped
    // which is checked in CameraNode::renderedNodesChanged()
    if(camera_node->renderedNodes.empty())
    {
      camera_node->reader.releaseAllFrames();
      camera->stop();
    }
    else
    {
      m_closing = wasOpen || (m_closing && camera_node->must_stop);
      camera_node->must_stop = true;
    }
  }
  else if(camera)
  {
    // No node left to honour must_stop.
    camera->stop();
  }
}

video_texture_input_device::~video_texture_input_device() { }

video_texture_input_protocol::video_texture_input_protocol(
    std::shared_ptr<::Video::ExternalInput> cam, GfxExecutionAction& ctx)
    : protocol_base{flags{}}
    , camera{std::move(cam)}
    , context{&ctx}
{
}

video_texture_input_protocol::~video_texture_input_protocol() { }

bool video_texture_input_protocol::pull(ossia::net::parameter_base&)
{
  return false;
}

bool video_texture_input_protocol::push(
    const ossia::net::parameter_base&, const ossia::value& v)
{
  return false;
}

bool video_texture_input_protocol::push_raw(const ossia::net::full_parameter_data&)
{
  return false;
}

bool video_texture_input_protocol::observe(ossia::net::parameter_base&, bool)
{
  return false;
}

bool video_texture_input_protocol::update(ossia::net::node_base& node_base)
{
  return false;
}

video_texture_input_parameter::video_texture_input_parameter(
    ossia::net::node_base& n, video_texture_input_protocol& proto)
    : texture_source_parameter{n, proto.context}
    , proto{proto}
{
  camera = proto.camera;

  node = new score::gfx::CameraNode(proto.camera);
  node_id = context->ui->register_node(std::unique_ptr<score::gfx::CameraNode>{node});

  proto.camera_node = node;
}

video_texture_input_parameter::~video_texture_input_parameter()
{
  proto.camera_node = nullptr;

  // Nothing will render from the camera again, so close it: an exclusive device
  // would otherwise stay open and starve the next opener.
  if(context_alive && *context_alive)
  {
    // The render thread owns the frames: unregister_node closes the capture
    // once the renderers have detached, which is the order avformat needs.
    if(node)
      node->must_stop = true;
    context->ui->unregister_node(node_id);
  }
  else if(camera)
  {
    // No render context left to act on must_stop.
    camera->stop();
  }
}

video_texture_input_node::video_texture_input_node(
    ossia::net::device_base& dev, std::string name)
    : m_device{dev}
    , m_parameter{std::make_unique<video_texture_input_parameter>(
          *this, dynamic_cast<video_texture_input_protocol&>(dev.get_protocol()))}
{
  m_name = std::move(name);
}

video_texture_input_node::~video_texture_input_node() { }

video_texture_input_parameter* video_texture_input_node::get_parameter() const
{
  return m_parameter.get();
}

ossia::net::device_base& video_texture_input_node::get_device() const
{
  return m_device;
}

ossia::net::node_base* video_texture_input_node::get_parent() const
{
  return m_parent;
}

ossia::net::node_base& video_texture_input_node::set_name(std::string)
{
  return *this;
}

ossia::net::parameter_base* video_texture_input_node::create_parameter(ossia::val_type)
{
  return m_parameter.get();
}

bool video_texture_input_node::remove_parameter()
{
  return false;
}

std::unique_ptr<ossia::net::node_base>
video_texture_input_node::make_child(const std::string& name_base)
{
  return std::make_unique<ossia::net::generic_node>(name_base, m_device, *this);
}

void video_texture_input_node::removing_child(ossia::net::node_base& node_base) { }

}
