#pragma once
#include <ossia/detail/small_vector.hpp>

#include <QtGui/private/qrhi_p.h>

namespace score::gfx
{
struct Port;

/**
 * @brief Whether the texture an input is pointed at is another one.
 *
 * NodeRenderer::updateInputTexture is called when an input's texture is
 * replaced, and also, for an input that takes its source's texture as it is
 * (Flag::GrabsFromSource: STATIC, 3D, array, cube), by the render list in
 * every frame with the texture it had already. A renderer that restarts
 * something when an input changes ("RUN_ONCE" passes, an accumulation) asks
 * here whether it did: the object, and its native handle (a texture created
 * again under the same object, its source resized, has another one).
 */
struct InputTextureIdentity
{
  bool changed(const Port& port, QRhiTexture* tex, QRhiTexture* depth = nullptr) noexcept
  {
    const Seen now{
        &port, tex, tex ? tex->nativeTexture().object : 0, depth,
        depth ? depth->nativeTexture().object : 0};
    for(Seen& s : m_seen)
    {
      if(s.port != &port)
        continue;
      if(s == now)
        return false;
      s = now;
      return true;
    }
    m_seen.push_back(now);
    return true;
  }

  void clear() noexcept { m_seen.clear(); }

private:
  struct Seen
  {
    const Port* port{};
    QRhiTexture* texture{};
    quint64 native{};
    QRhiTexture* depth{};
    quint64 depthNative{};
    bool operator==(const Seen&) const noexcept = default;
  };
  ossia::small_vector<Seen, 4> m_seen;
};
}
