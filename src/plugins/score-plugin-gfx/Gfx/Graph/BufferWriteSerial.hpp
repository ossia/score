#pragma once
#include <QtGui/private/qrhi_p.h>

#include <cstdint>
#include <score_plugin_gfx_export.h>

namespace score::gfx
{
/**
 * @brief QRhiBuffer::writeSerial(), where the Qt this is built against has it.
 *
 * A Qt with the "rhi: buffer write serial" patch gives every QRhiBuffer a
 * value that QRhi moves whenever it records an operation that may change the
 * buffer's content (create, resource updates, a store binding in a pass), and
 * a call for the writes it cannot see (native commands between
 * beginExternal() and endExternal()). Without the patch, and on a backend the
 * patch does not cover, the serial is 0: nothing is known, and
 * RenderList::bufferContentVersion falls back on what the writers report.
 *
 * Detected from the class itself: no configure-time check, no macro.
 */
template <typename Buffer = QRhiBuffer>
inline constexpr bool qrhiHasBufferWriteSerial = requires(Buffer& b) {
  { b.writeSerial() };
  { b.noteExternalWrite() };
};

template <typename Buffer>
inline uint64_t bufferWriteSerialOf(const Buffer& b) noexcept
{
  if constexpr(requires { b.writeSerial(); })
    return b.writeSerial();
  else
    return 0;
}

template <typename Buffer>
inline void noteExternalWriteOf(Buffer& b) noexcept
{
  if constexpr(requires { b.noteExternalWrite(); })
    b.noteExternalWrite();
}

/// 0: QRhi does not track the writes of this buffer.
inline uint64_t bufferWriteSerial(const QRhiBuffer* buf) noexcept
{
  return buf ? bufferWriteSerialOf(*buf) : 0;
}

/// RenderList::noteBufferContent / noteNativeBufferWrite, for the code that
/// does not see RenderList.
SCORE_PLUGIN_GFX_EXPORT void noteBufferContent(const QRhiBuffer* buf) noexcept;
SCORE_PLUGIN_GFX_EXPORT void noteNativeBufferWrite(QRhiBuffer* buf) noexcept;
}
