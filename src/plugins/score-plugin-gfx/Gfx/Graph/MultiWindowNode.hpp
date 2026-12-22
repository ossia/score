#pragma once
#include <atomic>
#include <Gfx/Graph/FloatImageIO.hpp>
#include <Gfx/Graph/OutputNode.hpp>
#include <Gfx/Graph/OutputQuality.hpp>
#include <Gfx/Graph/Utils.hpp>
#include <Gfx/WindowDevice.hpp>

#include <QMetaObject>

namespace score::gfx
{
class Window;

struct SCORE_PLUGIN_GFX_TEST_EXPORT MultiWindowNode : OutputNode
{
  explicit MultiWindowNode(
      Configuration conf, const std::vector<Gfx::OutputMapping>& mappings,
      QSize canvasSize = QSize{1280, 720});
  virtual ~MultiWindowNode();

  void startRendering() override;
  void render() override;
  void onRendererChange() override;
  bool canRender() const override;
  void stopRendering() override;

  void setRenderer(std::shared_ptr<RenderList> r) override;
  RenderList* renderer() const override;

  void createOutput(score::gfx::OutputConfiguration) override;
  void destroyOutput() override;
  void updateGraphicsAPI(GraphicsApi) override;
  void setVSyncCallback(std::function<void()>) override;

  std::shared_ptr<RenderState> renderState() const override;
  score::gfx::OutputNodeRenderer* createRenderer(RenderList& r) const noexcept override;
  Configuration configuration() const noexcept override;

  struct EdgeBlendData
  {
    float width{0.0f};
    float gamma{2.2f};
  };

  //! A calibration map as its texture holds it, converted by the thread that
  //! loads it: RGBA, half floats, or floats for the warp and points maps.
  struct MapTexels
  {
    int width{};
    int height{};
    QByteArray bytes;
  };

  //! A projector-pixel image shown as it is, top row first.
  struct CalibrationImage
  {
    int width{}, height{};
    std::vector<uint8_t> rgba;
  };

  enum MapSlot
  {
    WarpSlot,
    AlphaSlot,
    BetaSlot,
    ResponseSlot,
    Comp0Slot,
    Comp1Slot,
    Comp2Slot,
    PointsSlot,
    MapSlotCount,
    LutSlot = MapSlotCount
  };

  //! The files of OutputMaps an output loads: warp, alpha, beta, LUT, response,
  //! compensation, points.
  static constexpr int MapFileCount = 7;

  struct WindowOutput
  {
    std::shared_ptr<Window> window;
    QRhiSwapChain* swapChain{};
    QRhiRenderBuffer* depthStencil{};
    QRhiRenderPassDescriptor* renderPassDescriptor{};
    QRectF sourceRect{0, 0, 1, 1};

    EdgeBlendData blendLeft, blendRight, blendTop, blendBottom;

    Gfx::CornerWarp cornerWarp;

    int rotation{0};
    bool mirrorX{false};
    bool mirrorY{false};
    bool hasSwapChain{};

    QMetaObject::Connection visibleConnection;

    std::shared_ptr<QRhiReadbackResult> readback{std::make_shared<QRhiReadbackResult>()};
    int readbackRequests{};

    Gfx::OutputColor color;
    Gfx::OutputQuality quality;
    std::shared_ptr<const CubeLut> lut;
    std::shared_ptr<const MapTexels> warpMap;
    //! 99.5th percentile of the change in source u and v between valid
    //! warp-map texels: u, v along a row, then u, v along a column.
    std::array<float, 4> warpStep{};
    std::shared_ptr<const MapTexels> alphaMap;
    std::shared_ptr<const MapTexels> betaMap;
    //! First row: rgb = projector code for linear light (i / (width - 1))^2, so
    //! that dark codes have as many texels as bright ones. Then the mixing table.
    std::shared_ptr<const MapTexels> responseMap;
    //! Rows of the compensation matrix, rgba = (M_k0, M_k1, M_k2, o_k).
    std::array<std::shared_ptr<const MapTexels>, 3> compensationMaps;
    std::shared_ptr<const MapTexels> pointsMap;

    //! Bumped when the texture of a slot changes: MapSlot order, then the LUT.
    std::array<int, MapSlotCount + 1> mapVersions{};
    std::shared_ptr<const CalibrationImage> calibration;
    int calibrationVersion{};
    //! What each map field was loaded from: path, modification time and size.
    std::array<QString, MapFileCount> mapStamps;
    bool responseWithMixing{};
    //! The map load whose result this output takes.
    uint64_t mapRequest{};
    //! Whether the alpha / beta map holds linear light (a float map, an
    //! MPCDI alpha) rather than signal values (an 8 or 16-bit image).
    bool alphaLinear{}, betaLinear{};
    Gfx::BlendMapSpace blendSpace{};
  };

  //! The map fields of a WindowOutput, as a load produces them.
  struct LoadedMaps
  {
    std::shared_ptr<const MapTexels> warpMap, alphaMap, betaMap, responseMap, pointsMap;
    std::shared_ptr<const CubeLut> lut;
    std::array<std::shared_ptr<const MapTexels>, 3> compensationMaps;
    std::array<float, 4> warpStep{};
    std::array<QString, MapFileCount> mapStamps;
    bool responseWithMixing{};
    bool alphaLinear{}, betaLinear{};
    //! The MapSlot and LutSlot textures that changed.
    std::array<bool, MapSlotCount + 1> changed{};
  };

  const std::vector<WindowOutput>& windowOutputs() const noexcept
  {
    return m_windowOutputs;
  }

  // Stable offscreen render target used as the input target for the upstream
  // graph. Owned by the node so it exists independently of any window being
  // ready. Every upstream pipeline renders into this target; the per-window
  // blit pipelines sample from it.
  const TextureRenderTarget& offscreenTarget() const noexcept
  {
    return m_offscreenTarget;
  }

  void setRenderSize(QSize sz);
  void setSourceRect(int windowIndex, QRectF rect);
  void setEdgeBlend(int windowIndex, int side, float width, float gamma);
  void setCornerWarp(int windowIndex, const Gfx::CornerWarp& warp);
  void setTransform(int windowIndex, int rotation, bool mirrorX, bool mirrorY);
  void setWindowPosition(int windowIndex, QPoint pos);
  void setWindowSize(int windowIndex, QSize size);
  //! An index in QGuiApplication::screens()
  void setWindowScreen(int windowIndex, int screenIndex);
  //! What the output windows are made from, with what the setters changed
  const std::vector<Gfx::OutputMapping>& mappings() const noexcept { return m_mappings; }
  void setColor(int windowIndex, const Gfx::OutputColor& color);
  //! Arms a readback of the window's next presented frame into windowOutputs()[i].readback.
  //! Needs setReadbackSupport(true) before createOutput().
  void requestReadback(int windowIndex);
  void setReadbackSupport(bool b) noexcept { m_readbackSupport = b; }
  //! Loads the files on a worker thread; the output takes them on the GUI thread.
  void setMaps(int windowIndex, const Gfx::OutputMaps& maps);
  //! Whether a setMaps() load has not reached its output yet.
  bool mapsLoading() const noexcept { return m_mapsLoading > 0; }
  void setQuality(int windowIndex, const Gfx::OutputQuality& quality);
  void setCanvasLayout(const Gfx::CanvasLayout& layout) noexcept { m_canvasLayout = layout; }

  //! While set, window i shows images[i] pixel for pixel (black without one)
  //! instead of the canvas through its output stage: what a projector
  //! calibration projects. Windows keep their settings.
  void setCalibration(std::vector<std::shared_ptr<const CalibrationImage>> images);
  void clearCalibration();
  bool calibrating() const noexcept { return m_calibrating; }
  const Gfx::CanvasLayout& canvasLayout() const noexcept { return m_canvasLayout; }

  //! What the per-window blit does with a window's settings.
  struct EffectiveQuality
  {
    //! 0 linear, 1 trilinear, 2 anisotropic.
    int sampling{};
    //! Quantization levels the dither targets (255, 1023), 0 = off.
    int ditherLevels{};
    //! Encoding of the canvas for blending in linear light: 0 = gamma 2.2,
    //! 1 = linear (scRGB / linear P3 swap chains, and those that encode to sRGB
    //! on store), 2 = SMPTE ST 2084 (HDR10).
    int transfer{};
    //! The swap chain sRGB-encodes what the shader writes.
    bool srgbEncoded{};
  };
  //! Whether the swap chain of `wo` has the sRGB flag and encodes on store.
  bool encodesSrgb(const WindowOutput& wo) const noexcept;
  EffectiveQuality effectiveQuality(const WindowOutput& wo) const noexcept;
  //! Whether the warp map samples the canvas at more than a texel per output pixel.
  bool warpMinifies(const WindowOutput& wo) const noexcept;
  //! The canvas format and whether it needs mips, for the current settings.
  std::pair<QRhiTexture::Format, bool> canvasSpec() const noexcept;

  void setSwapchainFlag(Gfx::SwapchainFlag flag);
  Gfx::SwapchainFlag swapchainFlag() const noexcept { return m_swapchainFlag; }
  Gfx::SwapchainFormat swapchainFormat() const noexcept { return m_swapchainFormat; }

  //! The GPU resources the renderer holds for a window, for tests.
  struct RendererState
  {
    bool bakeTarget{};
    bool calibration{};
  };
  RendererState rendererState(int windowIndex) const;

  //! Distinct for every node made in the process.
  const uint64_t instance{++s_instances};
  void setSwapchainFormat(Gfx::SwapchainFormat format);
  //! Shows or hides an output window. Kept for the windows created afterwards:
  //! a hidden output stays hidden when the outputs are rebuilt.
  void setWindowVisible(int windowIndex, bool visible);
  //! Same, for whether the output window is full screen
  void setWindowFullScreen(int windowIndex, bool fullScreen);

  std::function<void(float)> onFps;
  // Called once all windows have been constructed in createOutput(),
  // before any of them has a swap chain. Used by multiwindow_device to
  // connect Qt signals.
  std::function<void()> onWindowsCreated;
  //! An output window was shown or hidden, whatever did it: closing it,
  //! setWindowVisible... Not called when the outputs are destroyed.
  std::function<void(int, bool)> onWindowVisibilityChanged;

private:
  static inline std::atomic<uint64_t> s_instances{};
  void renderBlack();
  // Per-window swap chain init / release. Idempotent and safe to call
  // multiple times (e.g. on window re-expose after a close).
  void initWindowSwapChain(int index);
  void releaseWindowSwapChain(int index);
  // (Re)creates the offscreen render target using the current
  // renderSize / renderFormat / samples in m_renderState. The
  // offscreen RPD is also assigned to m_renderState->renderPassDescriptor.
  void recreateOffscreenTarget();
  //! Queues a canvas rebuild when canvasSpec() needs more precision or mips,
  //! or, with allowMipDrop, fewer mips.
  void updateCanvasSpec(bool allowMipDrop = false);
  //! canvasSpec() that never drops precision while the output lives: a flip
  //! rebuilds the whole render list.
  std::pair<QRhiTexture::Format, bool> upgradedCanvas() const noexcept;
  //! Reloads the fields whose path or file changed; a failed reload of the
  //! same path keeps the map it had.
  void loadMaps(int windowIndex, const Gfx::OutputMaps& maps);
  void requestMaps(int windowIndex, const Gfx::OutputMaps& maps);
  int mapSizeLimit() const noexcept;
  QSize outputPixelSize(int windowIndex) const noexcept;
  //! `sz`, scaled down to the texture size limit of the GPU.
  QSize supportedCanvasSize(QSize sz) const;
  bool m_canvasMips{};
  uint64_t m_mapSerial{};
  int m_mapsLoading{};
  std::shared_ptr<int> m_alive{std::make_shared<int>()};
  bool m_canvasUpdateQueued{};
  bool m_canvasMipDrop{};
  bool m_readbackSupport{};

  Configuration m_conf;
  std::vector<Gfx::OutputMapping> m_mappings;
  QSize m_canvasSize;
  Gfx::CanvasLayout m_canvasLayout;
  std::vector<std::shared_ptr<const CalibrationImage>> m_calibration;
  bool m_calibrating{};
  std::vector<WindowOutput> m_windowOutputs;
  // Per mapping, outlives the windows; char as std::vector<bool> has no references
  std::vector<char> m_windowVisible;

  std::shared_ptr<RenderState> m_renderState;
  std::weak_ptr<RenderList> m_renderer;

  TextureRenderTarget m_offscreenTarget;

  Gfx::SwapchainFlag m_swapchainFlag{};
  Gfx::SwapchainFormat m_swapchainFormat{};
  std::function<void()> m_vsyncCallback;
  // Stored resize callback from createOutput() so per-window events can
  // request a full render-list rebuild (e.g. when a window becomes ready
  // after the render list has already been built).
  std::function<void()> m_onResize;
};
}
