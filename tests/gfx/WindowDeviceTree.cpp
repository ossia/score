// The ossia device trees of the window output device: Gfx/Window/WindowDevice.hpp
// and Gfx/Window/MultiWindowDevice.hpp.
//
// These headers are where the score::gfx nodes become remote-controllable: every
// window property (screen, position, size, fullscreen, cursor, render size, per
// output source rect / soft-edge blend) is an ossia parameter with a callback
// onto the ScreenNode / MultiWindowNode, and the input events travel the other
// way (mouse, tablet, keyboard -> parameters). Nothing of that is reachable
// without building the real device through the real protocol factory.
//
// Registered GUI: the devices create presented windows, so this needs a display
// and SKIPs cleanly without one.

#include "WindowedOutputCommon.hpp"

#include <Gfx/Graph/FloatImageIO.hpp>
#include <Gfx/Graph/MultiWindowNode.hpp>
#include <Gfx/Graph/ScreenNode.hpp>
#include <Gfx/GfxInputDevice.hpp>
#include <Gfx/GfxParameter.hpp>
#include <Gfx/Window/MultiWindowDevice.hpp>
#include <Gfx/WindowDevice.hpp>

#include <Explorer/Commands/Add/LoadDevice.hpp>
#include <Explorer/Commands/Update/UpdateDeviceSettings.hpp>
#include <Explorer/DeviceList.hpp>
#include <Explorer/DocumentPlugin/DeviceDocumentPlugin.hpp>

#include <Process/Dataflow/PortAddressComboBox.hpp>
#include <Process/ProjectConsolidation.hpp>
#include <Process/UnusedFiles.hpp>

#include <core/presenter/DocumentManager.hpp>
#include <score/command/Dispatchers/CommandDispatcher.hpp>

#include <core/document/Document.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>
#include <score_test/Platform.hpp>

#include <ossia/network/base/node_functions.hpp>
#include <ossia/network/base/parameter.hpp>

#include <QDateTime>
#include <QFile>
#include <QKeyEvent>
#include <QTemporaryDir>
#include <QMouseEvent>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using Catch::Approx;
using namespace Gfx;
using namespace score::test;
using namespace score::test::gfx;

namespace
{
struct Outcome
{
  bool skipped{};
  std::string skipReason;
};

Device::DeviceSettings makeSettings(WindowSettings ws, QString name)
{
  Device::DeviceSettings s;
  s.name = std::move(name);
  s.protocol = WindowProtocolFactory::static_concreteKey();
  s.deviceSpecificSettings = QVariant::fromValue(ws);
  return s;
}

ossia::net::parameter_base* param(ossia::net::device_base& dev, const char* path)
{
  auto* n = ossia::net::find_node(dev.get_root_node(), path);
  return n ? n->get_parameter() : nullptr;
}

bool hasNode(ossia::net::device_base& dev, const char* path)
{
  return ossia::net::find_node(dev.get_root_node(), path) != nullptr;
}

/// Push a value and let the device's run_async marshalling and the platform
/// catch up.
void push(ossia::net::parameter_base* p, const ossia::value& v)
{
  REQUIRE(p != nullptr);
  p->push_value(v);
  pump_for(120);
}

ossia::vec2f vec2(float a, float b)
{
  return ossia::vec2f{a, b};
}

/// The score::gfx sink the device's root parameter points at — the same hop
/// WindowDevice::window() takes to reach the ScreenNode.
template <typename T>
T* sinkOf(ossia::net::device_base& d)
{
  auto* p = d.get_root_node().get_parameter();
  if(auto* gp = dynamic_cast<gfx_parameter_base*>(p))
    return dynamic_cast<T*>(gp->node);
  return nullptr;
}

/// What the device explorer shows, and a document saves, for an address.
ossia::value explorerValue(
    Explorer::DeviceDocumentPlugin& plug, const QString& device, const QStringList& path)
{
  auto* n = Device::try_getNodeFromAddress(plug.rootNode(), State::Address{device, path});
  return n && n->is<Device::AddressSettings>() ? n->get<Device::AddressSettings>().value
                                               : ossia::value{};
}

/// Sets what a saved device tree says of an address.
void setSaved(Device::Node& tree, const QStringList& path, ossia::value v)
{
  auto* cur = &tree;
  for(const auto& name : path)
  {
    auto it = ossia::find_if(
        *cur, [&](const Device::Node& c) { return c.displayName() == name; });
    REQUIRE(it != cur->end());
    cur = &*it;
  }
  cur->get<Device::AddressSettings>().value = std::move(v);
}
}

TEST_CASE("Window device parameter tree", "[gfx][window][device]")
{
  Outcome o;
  bool connected{};
  std::vector<std::string> missing;
  QPoint posAfter;
  bool positioned{};
  QSize sizeAfter;
  bool cursorBlankAfter{}, cursorShownAfter{};
  QSize renderSizeAfter;
  int keyCode{-1};
  std::string keyText;
  int releaseCode{-1};
  ossia::vec2f posParamAfterMove{};
  ossia::vec2f clipAfterMove{9.f, 9.f}, glAfterMove{9.f, 9.f};
  std::vector<ossia::value> pointsAfterMove, pointsAfterPress, pointsAfterRelease;
  bool historyIsTexture{};
  bool historyHasNode{};
  std::vector<QString> inletAddresses, outletAddresses;

  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    positioned = score::test::windows_have_positions();
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    auto* doc = score::test::new_document(ctx);
    if(!doc)
    {
      o = {true, "no document delegate"};
      return;
    }

    WindowSettings ws;
    ws.mode = WindowMode::Single;
    WindowDevice dev{makeSettings(ws, "Win"), doc->context()};
    if(!dev.reconnect())
    {
      o = {true, "the window device could not connect (no gfx document plugin?)"};
      return;
    }
    connected = true;
    auto* d = dev.getDevice();
    REQUIRE(d != nullptr);
    pump_for(300);

    // The published address surface.
    for(const char* p :
        {"/screen", "/position", "/size", "/rendersize", "/fullscreen", "/fps",
         "/cursor/scaled", "/cursor/gl", "/cursor/clip", "/cursor/absolute",
         "/cursor/visible", "/touch/points", "/touch/history",
         "/tablet/scaled", "/tablet/absolute", "/tablet/z", "/tablet/pressure",
         "/tablet/tangential", "/tablet/rotation", "/tablet/tilt_x", "/tablet/tilt_y",
         "/key/press/code", "/key/press/text", "/key/release/code",
         "/key/release/text"})
      if(!hasNode(*d, p))
        missing.emplace_back(p);

    auto* screen = dev.window();
    if(!screen)
    {
      o = {true, "the device has no window (offscreen fallback)"};
      return;
    }

    push(param(*d, "/size"), vec2(360.f, 260.f));
    sizeAfter = screen->size();

    push(param(*d, "/position"), vec2(180.f, 140.f));
    posAfter = screen->position();

    // The window's own move must travel back into the parameter (the
    // lock-guarded round trip).
    screen->setPosition({240, 200});
    pump_for(200);
    if(auto* p = param(*d, "/position"))
    {
      const ossia::value cur = p->value();
      if(auto* v = cur.target<ossia::vec2f>())
        posParamAfterMove = *v;
    }

    push(param(*d, "/cursor/visible"), false);
    cursorBlankAfter = screen->cursor().shape() == Qt::BlankCursor;
    push(param(*d, "/cursor/visible"), true);
    cursorShownAfter = screen->cursor().shape() != Qt::BlankCursor;

    push(param(*d, "/rendersize"), vec2(200.f, 120.f));
    if(auto* sn = sinkOf<score::gfx::ScreenNode>(*d))
      if(auto st = sn->renderState())
        renderSizeAfter = st->renderSize;

    // Input travelling the other way.
    {
      QKeyEvent press{QEvent::KeyPress, Qt::Key_F5, Qt::NoModifier, QStringLiteral("x")};
      QCoreApplication::sendEvent(screen, &press);
      QKeyEvent rel{QEvent::KeyRelease, Qt::Key_F5, Qt::NoModifier, QStringLiteral("x")};
      QCoreApplication::sendEvent(screen, &rel);
      pump_for(120);
    }
    if(auto* p = param(*d, "/key/press/code"))
    {
      const ossia::value cur = p->value();
      if(auto* v = cur.target<int>())
        keyCode = *v;
    }
    if(auto* p = param(*d, "/key/press/text"))
    {
      const ossia::value cur = p->value();
      if(auto* v = cur.target<std::string>())
        keyText = *v;
    }
    if(auto* p = param(*d, "/key/release/code"))
    {
      const ossia::value cur = p->value();
      if(auto* v = cur.target<int>())
        releaseCode = *v;
    }

    // The pointer, as vertexshaderart reads it (main.js recordMouseMove /
    // recordMouseDown / recordMouseUp): a quarter of the way right and down
    // is (-0.5, 0.5) in clip space, y up; the button is pressure 1 on slot 0.
    {
      const QSizeF sz = screen->size();
      const QPointF at{sz.width() / 4., sz.height() / 4.};
      auto points = [&] {
        std::vector<ossia::value> r;
        if(auto* p = param(*d, "/touch/points"))
        {
          const ossia::value v = p->value();
          if(auto* l = v.target<std::vector<ossia::value>>())
            r = *l;
        }
        return r;
      };
      QMouseEvent move{
          QEvent::MouseMove, at, screen->mapToGlobal(at), Qt::NoButton, Qt::NoButton,
          Qt::NoModifier};
      QCoreApplication::sendEvent(screen, &move);
      pump_for(120);
      if(auto* p = param(*d, "/cursor/clip"))
      {
        const ossia::value cur = p->value();
        if(auto* v = cur.target<ossia::vec2f>())
          clipAfterMove = *v;
      }
      if(auto* p = param(*d, "/cursor/gl"))
      {
        const ossia::value cur = p->value();
        if(auto* v = cur.target<ossia::vec2f>())
          glAfterMove = *v;
      }
      pointsAfterMove = points();
      QMouseEvent press{
          QEvent::MouseButtonPress, at, screen->mapToGlobal(at), Qt::LeftButton,
          Qt::LeftButton, Qt::NoModifier};
      QCoreApplication::sendEvent(screen, &press);
      pump_for(120);
      pointsAfterPress = points();
      QMouseEvent release{
          QEvent::MouseButtonRelease, at, screen->mapToGlobal(at), Qt::LeftButton,
          Qt::NoButton, Qt::NoModifier};
      QCoreApplication::sendEvent(screen, &release);
      pump_for(120);
      pointsAfterRelease = points();
      if(auto* p = param(*d, "/touch/history"))
        historyIsTexture = p->get_type() == ossia::parameter_type::TEXTURE;
      if(auto* p = dynamic_cast<texture_source_parameter*>(param(*d, "/touch/history")))
        historyHasNode = p->source().node != score::gfx::invalid_node_index;
    }

    // What a texture inlet and a texture outlet can pick on this device: the
    // window shows what an outlet sends it, an inlet reads touch/history.
    for(const auto& a : Process::listPortAddresses(dev, Process::PortType::Texture, true))
      inletAddresses.push_back(a.toString());
    for(const auto& a : Process::listPortAddresses(dev, Process::PortType::Texture, false))
      outletAddresses.push_back(a.toString());

    dev.disconnect();
    pump_for(120);
  });

  if(o.skipped)
    SKIP(o.skipReason);

  REQUIRE(connected);
  CHECK(clipAfterMove[0] == Approx(-0.5f).margin(0.02f));
  CHECK(clipAfterMove[1] == Approx(0.5f).margin(0.02f));
  CHECK(glAfterMove[0] == Approx(0.25f).margin(0.01f));
  CHECK(glAfterMove[1] == Approx(0.75f).margin(0.01f));
  auto slot0 = [](const std::vector<ossia::value>& pts) {
    ossia::vec3f r{9.f, 9.f, 9.f};
    if(!pts.empty())
      if(auto* v = pts[0].target<ossia::vec3f>())
        r = *v;
    return r;
  };
  CHECK(pointsAfterMove.size() == 32);
  CHECK(slot0(pointsAfterMove)[0] == Approx(-0.5f).margin(0.02f));
  CHECK(slot0(pointsAfterMove)[1] == Approx(0.5f).margin(0.02f));
  CHECK(slot0(pointsAfterMove)[2] == Approx(0.f));
  CHECK(slot0(pointsAfterPress)[2] == Approx(1.f));
  CHECK(slot0(pointsAfterRelease)[0] == Approx(-0.5f).margin(0.02f));
  CHECK(slot0(pointsAfterRelease)[2] == Approx(0.f));
  CHECK(historyIsTexture);
  CHECK(historyHasNode);
  CHECK(inletAddresses == std::vector<QString>{"Win:/touch/history"});
  CHECK(outletAddresses == std::vector<QString>{"Win:/"});
  INFO("missing addresses: " << missing.size());
  for(auto& m : missing)
    UNSCOPED_INFO("  missing " << m);
  CHECK(missing.empty());

  CHECK(sizeAfter == QSize{360, 260});
  if(positioned)
  {
    CHECK(posAfter == QPoint{180, 140});
    CHECK(posParamAfterMove[0] == Approx(240.f).margin(1.f));
    CHECK(posParamAfterMove[1] == Approx(200.f).margin(1.f));
  }
  CHECK(cursorBlankAfter);
  CHECK(cursorShownAfter);
  CHECK(renderSizeAfter == QSize{200, 120});
  CHECK(keyCode == int(Qt::Key_F5));
  CHECK(keyText == "x");
  CHECK(releaseCode == int(Qt::Key_F5));
}

TEST_CASE("Multi-window device parameter tree", "[gfx][window][device]")
{
  Outcome o;
  bool connected{};
  std::vector<std::string> missing;
  int windowCount{};
  QRectF src0, src1;
  float blendW{}, blendG{}, blendW2{}, blendG2{};
  QSize offscreenAfter;
  QSize win0SizeAfter;

  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    auto* doc = score::test::new_document(ctx);
    if(!doc)
    {
      o = {true, "no document delegate"};
      return;
    }

    OutputMapping left, right;
    left.sourceRect = {0.0, 0.0, 0.5, 1.0};
    left.windowPosition = {20, 40};
    left.windowSize = {192, 144};
    right.sourceRect = {0.5, 0.0, 0.5, 1.0};
    right.windowPosition = {240, 40};
    right.windowSize = {192, 144};

    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs = {left, right};

    WindowDevice dev{makeSettings(ws, "MultiWin"), doc->context()};
    if(!dev.reconnect())
    {
      o = {true, "the multi-window device could not connect"};
      return;
    }
    connected = true;
    auto* d = dev.getDevice();
    REQUIRE(d != nullptr);
    pump_for(400);

    for(const char* p :
        {"/fps", "/rendersize", "/0/cursor/scaled", "/0/cursor/gl", "/0/size",
         "/0/position", "/0/fullscreen", "/0/screen", "/0/source/position",
         "/0/source/size", "/0/blend/left/width", "/0/blend/left/gamma",
         "/0/blend/right/width", "/0/blend/top/width", "/0/blend/bottom/width",
         "/0/key/press/code", "/1/size", "/1/source/position", "/1/blend/left/width"})
      if(!hasNode(*d, p))
        missing.emplace_back(p);
    // Exactly two per-window subtrees.
    CHECK_FALSE(hasNode(*d, "/2/size"));

    auto* node = sinkOf<score::gfx::MultiWindowNode>(*d);
    if(!node)
    {
      o = {true, "the device is not in multi-window mode"};
      return;
    }
    windowCount = int(node->windowOutputs().size());

    // Source rect: position and size are separate parameters onto the same rect.
    push(param(*d, "/0/source/position"), vec2(0.25f, 0.10f));
    push(param(*d, "/0/source/size"), vec2(0.40f, 0.60f));
    if(windowCount == 2)
    {
      src0 = node->windowOutputs()[0].sourceRect;
      src1 = node->windowOutputs()[1].sourceRect;
    }

    // Blend: width and gamma are separate parameters and must not clobber
    // each other.
    push(param(*d, "/0/blend/left/width"), 0.125f);
    push(param(*d, "/0/blend/left/gamma"), 1.75f);
    if(windowCount >= 1)
    {
      blendW = node->windowOutputs()[0].blendLeft.width;
      blendG = node->windowOutputs()[0].blendLeft.gamma;
    }
    push(param(*d, "/0/blend/bottom/gamma"), 3.0f);
    push(param(*d, "/0/blend/bottom/width"), 0.0625f);
    if(windowCount >= 1)
    {
      blendW2 = node->windowOutputs()[0].blendBottom.width;
      blendG2 = node->windowOutputs()[0].blendBottom.gamma;
    }

    push(param(*d, "/rendersize"), vec2(640.f, 360.f));
    if(auto* t = node->offscreenTarget().texture)
      offscreenAfter = t->pixelSize();

    push(param(*d, "/1/size"), vec2(260.f, 200.f));
    if(windowCount == 2)
      if(auto& w = node->windowOutputs()[1].window)
        win0SizeAfter = w->size();

    dev.disconnect();
    pump_for(200);
  });

  if(o.skipped)
    SKIP(o.skipReason);

  REQUIRE(connected);
  for(auto& m : missing)
    UNSCOPED_INFO("  missing " << m);
  CHECK(missing.empty());
  REQUIRE(windowCount == 2);

  CHECK(src0.x() == Approx(0.25).margin(0.001));
  CHECK(src0.y() == Approx(0.10).margin(0.001));
  CHECK(src0.width() == Approx(0.40).margin(0.001));
  CHECK(src0.height() == Approx(0.60).margin(0.001));
  // Window 1 was not addressed and keeps its mapping.
  CHECK(src1.x() == Approx(0.5).margin(0.001));
  CHECK(src1.width() == Approx(0.5).margin(0.001));

  CHECK(blendW == Approx(0.125f).margin(0.001));
  // The gamma push must have carried the width over rather than resetting it.
  CHECK(blendG == Approx(1.75f).margin(0.001));
  CHECK(blendW2 == Approx(0.0625f).margin(0.001));
  CHECK(blendG2 == Approx(3.0f).margin(0.001));

  CHECK(offscreenAfter == QSize{640, 360});
  CHECK(win0SizeAfter == QSize{260, 200});
}

TEST_CASE("Multi-window device warp, color and maps parameters", "[gfx][window][device]")
{
  Outcome o;
  bool connected{};
  std::vector<std::string> missing;
  QPointF tl, br;
  Gfx::OutputColor color;
  bool alphaLoaded{};
  float storedGain{};

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString alpha = dir.filePath("alpha.pfm");
  {
    score::gfx::FloatImage img;
    img.width = 4;
    img.height = 4;
    img.channels = 1;
    img.data.assign(16, 0.5f);
    REQUIRE(score::gfx::writePFM(alpha, img));
  }

  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    auto* doc = score::test::new_document(ctx);
    if(!doc)
    {
      o = {true, "no document delegate"};
      return;
    }

    OutputMapping m;
    m.windowPosition = {20, 40};
    m.windowSize = {192, 144};
    m.cornerWarp.bottomRight = {0.9, 0.95};

    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs = {m};

    WindowDevice dev{makeSettings(ws, "MultiWinCal"), doc->context()};
    if(!dev.reconnect())
    {
      o = {true, "the multi-window device could not connect"};
      return;
    }
    connected = true;
    auto* d = dev.getDevice();
    REQUIRE(d != nullptr);
    pump_for(400);

    for(const char* p :
        {"/0/warp/tl", "/0/warp/tr", "/0/warp/bl", "/0/warp/br", "/0/color/gain",
         "/0/color/offset", "/0/color/gamma", "/0/color/linear", "/0/maps/warp",
         "/0/maps/alpha", "/0/maps/beta", "/0/maps/blend_space"})
      if(!hasNode(*d, p))
        missing.emplace_back(p);

    auto* node = sinkOf<score::gfx::MultiWindowNode>(*d);
    REQUIRE(node);
    REQUIRE(!node->windowOutputs().empty());

    if(auto* p = param(*d, "/0/warp/br"))
    {
      const auto val = p->value();
      const auto v = val.target<ossia::vec2f>();
      CHECK(v);
      if(v)
        CHECK((*v)[0] == Approx(0.9f));
    }

    push(param(*d, "/0/warp/tl"), vec2(0.1f, 0.2f));
    push(param(*d, "/0/color/gain"), ossia::vec3f{0.5f, 0.6f, 0.7f});
    push(param(*d, "/0/color/offset"), ossia::vec3f{0.01f, 0.02f, 0.03f});
    push(param(*d, "/0/color/gamma"), 2.2f);
    push(param(*d, "/0/color/linear"), true);
    // Relative to the document, saved after the device was made.
    doc->metadata().setFileName(dir.filePath("show.score"));
    push(param(*d, "/0/maps/alpha"), std::string("alpha.pfm"));
    pump_until([&] { return !node->mapsLoading(); }, 10000);

    {
      const auto& wo = node->windowOutputs()[0];
      tl = wo.cornerWarp.topLeft;
      br = wo.cornerWarp.bottomRight;
      color = wo.color;
      alphaLoaded = wo.alphaMap && wo.alphaMap->width == 4;
      storedGain = node->mappings()[0].color.gain[1];
    }

    dev.disconnect();
    pump_for(200);
  });

  if(o.skipped)
    SKIP(o.skipReason);

  REQUIRE(connected);
  for(auto& m : missing)
    UNSCOPED_INFO("  missing " << m);
  CHECK(missing.empty());
  CHECK(tl.x() == Approx(0.1).margin(1e-4));
  CHECK(tl.y() == Approx(0.2).margin(1e-4));
  CHECK(br.x() == Approx(0.9).margin(1e-4));
  CHECK(br.y() == Approx(0.95).margin(1e-4));
  CHECK(color.gain[1] == Approx(0.6f));
  CHECK(color.offset[2] == Approx(0.03f));
  CHECK(color.gamma == Approx(2.2f));
  CHECK(color.linearBlend);
  CHECK(alphaLoaded);
  // Kept by the node across an output rebuild.
  CHECK(storedGain == Approx(0.6f));
}

TEST_CASE("Multi-window device locates map files and matches calibration suffixes", "[gfx][window][device][calibration]")
{
  score::PathRoots roots;
  roots.documentFile = QStringLiteral("/shows/hall/hall.score");
  OutputMaps m;
  m.alpha = QStringLiteral("cal/room.alpha.pfm");
  m.warp = QStringLiteral("<PROJECT>:/cal/room.mpcdi#proj1");
  m.lut = QStringLiteral("/abs/grade.cube");
  const auto l = locatedMaps(m, roots);
  CHECK(l.alpha == QStringLiteral("/shows/hall/cal/room.alpha.pfm"));
  CHECK(l.warp == QStringLiteral("/shows/hall/cal/room.mpcdi#proj1"));
  CHECK(l.lut == m.lut);
  CHECK(l.beta.isEmpty());

  const auto& slots = calibrationFileSlots();
  CHECK(isCalibrationFileOf("/a/room.ALPHA.pfm", "/a/room", slots[0]));
  CHECK(calibrationBase("/a/room.ALPHA.pfm") == "/a/room");
  for(const char* s :
      {"", ".json", ".xyz.pfm", ".valid.pfm", ".measured.json", ".measured.xyz.pfm",
       ".measured.valid.pfm", ".blend.json", ".alpha.pfm", ".beta.pfm", ".response.json",
       ".response.cube", ".crf.json", ".comp.json", ".comp0.pfm", ".comp1.pfm", ".comp2.pfm",
       ".compoffset.pfm", ".cube", ".lut.cube", ".warp.pfm", ".warp.valid.pfm"})
  {
    INFO(s);
    CHECK(calibrationBase(QStringLiteral("/a/room_p1") + s) == "/a/room_p1");
  }
  CHECK_FALSE(isCalibrationFileOf("/a/Room.alpha.pfm", "/a/room", slots[0]));
  CHECK_FALSE(isCalibrationFileOf("/a/room.beta.pfm", "/a/room", slots[0]));
}

TEST_CASE("Multi-window device follows its calibration files on disk", "[gfx][window][device][calibration]")
{
  Outcome o;
  bool connected{};
  int alphaAtStart{}, alphaAfterRewrite{}, betaAfterCreate{}, alphaOther{};
  std::string alphaParam, calibrationParam;

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString base = dir.filePath("room");
  const QString other = dir.filePath("other");
  auto writeGrey = [](const QString& path, int size, float v) {
    score::gfx::FloatImage img;
    img.width = size;
    img.height = size;
    img.channels = 1;
    img.data.assign(size * size, v);
    REQUIRE(score::gfx::writePFM(path, img));
  };
  writeGrey(base + ".alpha.pfm", 4, 0.5f);
  writeGrey(other + ".alpha.pfm", 6, 0.25f);
  {
    QFile f{base + ".json"};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("{}");
  }

  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    auto* doc = score::test::new_document(ctx);
    if(!doc)
    {
      o = {true, "no document delegate"};
      return;
    }

    OutputMapping m;
    m.windowPosition = {20, 40};
    m.windowSize = {160, 120};
    m.maps.calibration = base + ".json";

    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs = {m};

    WindowDevice dev{makeSettings(ws, "MultiWinLive"), doc->context()};
    if(!dev.reconnect())
    {
      o = {true, "the multi-window device could not connect"};
      return;
    }
    connected = true;
    auto* d = dev.getDevice();
    REQUIRE(d != nullptr);
    pump_for(400);
    auto* node = sinkOf<score::gfx::MultiWindowNode>(*d);
    REQUIRE(node);
    REQUIRE(!node->windowOutputs().empty());
    auto alphaWidth = [&] {
      const auto& a = node->windowOutputs()[0].alphaMap;
      return a ? a->width : 0;
    };
    auto betaWidth = [&] {
      const auto& b = node->windowOutputs()[0].betaMap;
      return b ? b->width : 0;
    };
    alphaAtStart = alphaWidth();

    // The watcher debounces 300 ms, and polls once a second without inotify.
    QFile::remove(base + ".alpha.pfm");
    pump_for(50);
    writeGrey(base + ".alpha.pfm", 8, 0.5f);
    pump_until([&] { return alphaWidth() == 8; }, 5000);
    alphaAfterRewrite = alphaWidth();

    writeGrey(base + ".beta.pfm", 5, 0.01f);
    pump_until([&] { return betaWidth() == 5; }, 5000);
    betaAfterCreate = betaWidth();

    push(param(*d, "/0/maps/calibration"), QString(other + ".json").toStdString());
    pump_until([&] { return !node->mapsLoading(); }, 10000);
    alphaOther = alphaWidth();
    if(auto* p = param(*d, "/0/maps/alpha"))
      alphaParam = ossia::convert<std::string>(p->value());
    if(auto* p = param(*d, "/0/maps/calibration"))
      calibrationParam = ossia::convert<std::string>(p->value());

    dev.disconnect();
    pump_for(200);
  });

  if(o.skipped)
    SKIP(o.skipReason);
  REQUIRE(connected);
  CHECK(alphaAtStart == 4);
  CHECK(alphaAfterRewrite == 8);
  CHECK(betaAfterCreate == 5);
  CHECK(alphaOther == 6);
  CHECK(alphaParam == QString(other + ".alpha.pfm").toStdString());
  CHECK(calibrationParam == QString(other + ".json").toStdString());
}

TEST_CASE("A calibration fills only the slots its last run wrote", "[gfx][window][calibration]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString base = dir.filePath("room");
  auto write = [](const QString& path, const QByteArray& bytes) {
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(bytes);
  };
  auto setTime = [](const QString& path, const QDateTime& t) {
    QFile f{path};
    REQUIRE(f.open(QIODevice::ReadWrite));
    REQUIRE(f.setFileTime(t, QFileDevice::FileModificationTime));
  };
  for(const char* s : {".response.json", ".comp.json", ".alpha.pfm", ".beta.pfm", ".cube"})
    write(base + s, "x");
  write(base + ".json", R"({"files":["room.xyz.pfm","room.response.json"]})");
  write(base + ".blend.json", R"({"alphaMap":"room.alpha.pfm","betaMap":"room.beta.pfm"})");
  const auto t0 = QDateTime::currentDateTime().addSecs(-60);
  setTime(base + ".json", t0);
  setTime(base + ".blend.json", t0.addSecs(10));

  OutputMaps m;
  applyCalibration(m, base + ".json");
  CHECK(m.response == base + ".response.json");
  CHECK(m.compensation.isEmpty());
  CHECK(m.alpha == base + ".alpha.pfm");
  CHECK(m.beta == base + ".beta.pfm");
  CHECK(m.lut == base + ".cube");

  // A newer run without a blend: the old blend maps are no longer its own.
  setTime(base + ".json", t0.addSecs(20));
  CHECK(refreshCalibration(m));
  CHECK(m.alpha.isEmpty());
  CHECK(m.beta.isEmpty());
  CHECK(m.response == base + ".response.json");
  CHECK(m.compensation.isEmpty());

  // Runs with an id: the content tells, whatever a copy did to the times.
  write(base + ".json", R"({"files":["room.response.json"],"run":"b"})");
  write(
      base + ".blend.json",
      R"({"alphaMap":"room.alpha.pfm","betaMap":"room.beta.pfm","run":"b"})");
  setTime(base + ".json", t0.addSecs(40));
  setTime(base + ".blend.json", t0.addSecs(30));
  CHECK(refreshCalibration(m));
  CHECK(m.alpha == base + ".alpha.pfm");
  CHECK(m.beta == base + ".beta.pfm");

  write(base + ".json", R"({"files":["room.response.json"],"run":"c"})");
  setTime(base + ".json", t0);
  static QStringList log;
  log.clear();
  const auto previous = qInstallMessageHandler(
      [](QtMsgType, const QMessageLogContext&, const QString& msg) { log.push_back(msg); });
  const bool dropped = refreshCalibration(m);
  qInstallMessageHandler(previous);
  CHECK(dropped);
  CHECK(m.alpha.isEmpty());
  CHECK(m.beta.isEmpty());
  CHECK(log.filter("room.alpha.pfm").size() == 1);
  CHECK(log.filter("room.beta.pfm").size() == 1);

  // A calibration that lists nothing takes what it finds.
  write(base + ".json", "{}");
  CHECK(refreshCalibration(m));
  CHECK(m.compensation == base + ".comp.json");
  CHECK(m.alpha == base + ".alpha.pfm");
}

TEST_CASE("Consolidating a project takes the calibration of its outputs", "[gfx][window][calibration][consolidation]")
{
  Outcome o;
  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    QTemporaryDir projectDir, mediaDir;
    REQUIRE(projectDir.isValid());
    REQUIRE(mediaDir.isValid());
    const QString project = QFileInfo{projectDir.path()}.canonicalFilePath();
    const QString media = QFileInfo{mediaDir.path()}.canonicalFilePath();
    REQUIRE(QDir{media}.mkpath("cal"));
    REQUIRE(QDir{media}.mkpath("hand"));
    const QStringList set{"room.json",       "room.blend.json",    "room.alpha.pfm",
                          "room.comp.json",  "room.comp0.pfm",     "room.comp1.pfm",
                          "room.comp2.pfm",  "room.compoffset.pfm", "room_p1.json",
                          "room_p1.xyz.pfm", "room_p1.valid.pfm",  "room_p1.alpha.pfm"};
    for(const auto& f : set + QStringList{"other.alpha.pfm"})
    {
      QFile out{media + "/cal/" + f};
      REQUIRE(out.open(QIODevice::WriteOnly));
      out.write(f.endsWith(".json") ? QByteArray("{}") : f.toUtf8());
    }
    for(const char* f : {"w.xyz.pfm", "w.valid.pfm"})
    {
      QFile out{media + "/hand/" + f};
      REQUIRE(out.open(QIODevice::WriteOnly));
      out.write(f);
    }

    auto* doc = score::test::new_document(ctx);
    if(!doc)
    {
      o = {true, "no document delegate"};
      return;
    }
    REQUIRE(ctx.docManager.saveDocumentAs(*doc, project + "/project.score"));

    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs.resize(2);
    for(int i = 0; i < 2; i++)
    {
      ws.outputs[i].windowPosition = {20 + 200 * i, 40};
      ws.outputs[i].windowSize = {160, 120};
    }
    applyCalibration(ws.outputs[0].maps, media + "/cal/room.json");
    applyCalibration(ws.outputs[1].maps, media + "/cal/room_p1.json");
    ws.outputs[0].maps.warp = media + "/hand/w.xyz.pfm";
    REQUIRE_FALSE(ws.outputs[0].maps.compensation.isEmpty());

    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    plug.updateProxy.loadDevice(Device::Node{makeSettings(ws, "Cal"), nullptr});

    const auto report = Process::consolidateProjectFiles(doc->context(), {});
    INFO(report.entries.size());

    auto* dev = plug.list().findDevice("Cal");
    REQUIRE(dev);
    const auto got = dev->settings().deviceSpecificSettings.value<WindowSettings>();
    REQUIRE(got.outputs.size() == 2);
    const auto& a = got.outputs[0].maps;
    const auto& b = got.outputs[1].maps;
    CHECK(a.calibration == "<PROJECT>:Data/cal/room.json");
    CHECK(a.alpha == "<PROJECT>:Data/cal/room.alpha.pfm");
    CHECK(a.compensation == "<PROJECT>:Data/cal/room.comp.json");
    CHECK(a.warp == "<PROJECT>:Data/hand/w.xyz.pfm");
    CHECK(b.calibration == "<PROJECT>:Data/cal/room_p1.json");
    CHECK(b.alpha == "<PROJECT>:Data/cal/room_p1.alpha.pfm");
    for(const auto& f : set)
    {
      INFO(f.toStdString());
      CHECK(QFileInfo::exists(project + "/Data/cal/" + f));
    }
    CHECK_FALSE(QFileInfo::exists(project + "/Data/cal/other.alpha.pfm"));
    CHECK(QFileInfo::exists(project + "/Data/hand/w.valid.pfm"));

    CHECK(Process::analyzeUnusedFiles(doc->context(), {}).entries.empty());

    plug.updateProxy.removeDevice(makeSettings(ws, "Cal"));
    pump_for(200);
  });
  if(o.skipped)
    SKIP(o.skipReason);
}

TEST_CASE("The files a map is made of are all watched", "[gfx][window][calibration]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  auto write = [&](const char* name, const QByteArray& bytes) {
    const QString path = dir.filePath(name);
    QDir{}.mkpath(QFileInfo{path}.absolutePath());
    QFile f{path};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write(bytes);
  };
  write("w.xyz.pfm", "x");
  write("c.comp.json", R"({"rows":["r0.pfm","r1.pfm","r2.pfm"],"offset":"o.pfm"})");
  OutputMaps m;
  m.warp = dir.filePath("w.xyz.pfm");
  m.compensation = dir.filePath("c.comp.json");
  auto last = mapsSignature(m);
  for(const char* f : {"w.valid.pfm", "r0.pfm", "r2.pfm", "o.pfm"})
  {
    write(f, "x");
    INFO(f);
    CHECK(mapsSignature(m) != last);
    CHECK(watchedCalibrationFiles({m}).contains(dir.filePath(f)));
    last = mapsSignature(m);
  }
  CHECK(mapsSignature(m) == last);

  // A calibration on a disk that is mounted later.
  run_in_gui_app([&](const score::GUIApplicationContext&) {
    int changes = 0;
    CalibrationWatcher watcher{[&] { changes++; }, 50};
    const QString file = dir.filePath("disk/cal/room.json");
    watcher.setFiles({file});
    CHECK(watcher.watched() == QStringList{QFileInfo{dir.path()}.absoluteFilePath()});
    write("disk/cal/room.json", "{}");
    CHECK(pump_until([&] { return changes > 0; }, 5000));
    watcher.setFiles({file});
    CHECK(watcher.watched().contains(QFileInfo{file}.absoluteFilePath()));
  });
}

TEST_CASE("A map turned off stays off while its calibration is attached", "[gfx][window][calibration]")
{
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString base = dir.filePath("room");
  auto touch = [&](const char* s) {
    QFile f{base + s};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("{}");
  };
  for(const char* s : {".json", ".alpha.pfm", ".comp.json"})
    touch(s);

  OutputMaps m;
  CHECK(applyCalibration(m, base + ".json") == 2);
  setMapFile(m, &OutputMaps::compensation, {});
  CHECK_FALSE(refreshCalibration(m));
  CHECK(m.compensation.isEmpty());
  CHECK(m.alpha == base + ".alpha.pfm");

  OutputMapping saved;
  saved.maps = m;
  score::test::run_in_app([&](const score::GUIApplicationContext&) {
    JSONReader r;
    r.readFrom(saved);
    CHECK(fromJson<OutputMapping>(r.toByteArray()).maps.off == m.off);
    CHECK(DataStreamWriter::unmarshall<OutputMapping>(DataStreamReader::marshall(saved)).maps.off
          == m.off);
  });

  // The others still follow: a file that appears is taken.
  touch(".beta.pfm");
  CHECK(refreshCalibration(m));
  CHECK(m.beta == base + ".beta.pfm");
  CHECK(m.compensation.isEmpty());

  setMapFile(m, &OutputMaps::compensation, "/other.comp.json");
  CHECK(m.off == 0);
  setMapFile(m, &OutputMaps::compensation, {});
  CHECK(applyCalibration(m, base + ".json") == 3);
  CHECK(m.compensation == base + ".comp.json");
}

TEST_CASE(
    "Multi-window device: the saved tree does not override the maps of the settings",
    "[gfx][window][device][calibration][load]")
{
  Outcome o;
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString base = dir.filePath("room");
  {
    score::gfx::FloatImage img;
    img.width = img.height = 4;
    img.channels = 1;
    img.data.assign(16, 0.5f);
    REQUIRE(score::gfx::writePFM(base + ".alpha.pfm", img));
    QFile f{base + ".json"};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("{}");
  }
  const std::string alpha = QString(base + ".alpha.pfm").toStdString();

  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    OutputMapping m;
    m.windowPosition = {20, 40};
    m.windowSize = {160, 120};
    m.color.gain = {0.5f, 0.5f, 0.5f};
    m.blendLeft = {0.25f, 2.f};
    applyCalibration(m.maps, base + ".json");
    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs = {m};
    const auto set = makeSettings(ws, "MultiWinSaved");

    // The tree of the same device, saved where the project was before
    Device::Node saved{set, nullptr};
    {
      WindowDevice other{set, doc->context()};
      REQUIRE(other.reconnect());
      saved = static_cast<Device::DeviceInterface&>(other).refresh();
      saved.set(set);
      other.disconnect();
      pump_for(100);
    }
    setSaved(saved, {"0", "maps", "alpha"}, std::string{"/elsewhere/room.alpha.pfm"});
    setSaved(saved, {"0", "maps", "calibration"}, std::string{});
    setSaved(saved, {"0", "color", "gain"}, ossia::vec3f{1.f, 1.f, 1.f});
    setSaved(saved, {"0", "blend", "left", "width"}, 0.f);
    setSaved(saved, {"0", "size"}, vec2(320, 240));
    setSaved(saved, {"0", "show"}, false);
    setSaved(saved, {"rendersize"}, vec2(640, 360));

    auto* dev = [&] {
      plug.updateProxy.loadDevice(saved);
      return dynamic_cast<WindowDevice*>(plug.list().findDevice("MultiWinSaved"));
    }();
    REQUIRE(dev);

    auto check = [&] {
      auto node = [&] { return sinkOf<score::gfx::MultiWindowNode>(*dev->getDevice()); };
      REQUIRE(dev->getDevice());
      REQUIRE(node());
      pump_for(200);
      pump_until([&] { return !node()->mapsLoading(); }, 10000);
      const auto& cur = node()->mappings()[0];
      CHECK(cur.maps.alpha.toStdString() == alpha);
      CHECK(cur.maps.calibration == base + ".json");
      CHECK(cur.color.gain[0] == 1.f);
      CHECK(cur.blendLeft.width == 0.f);
      REQUIRE(node()->renderState());
      CHECK(node()->renderState()->renderSize == QSize{640, 360});

      auto shown = [&](QStringList path) { return explorerValue(plug, "MultiWinSaved", path); };
      CHECK(shown({"0", "maps", "alpha"}) == ossia::value{alpha});
      CHECK(shown({"0", "color", "gain"}) == ossia::value{ossia::vec3f{1.f, 1.f, 1.f}});
      CHECK(shown({"0", "blend", "left", "width"}) == ossia::value{0.f});
      CHECK(shown({"0", "size"}) == ossia::value{vec2(320, 240)});
      CHECK(shown({"0", "show"}) == ossia::value{false});
      CHECK(shown({"rendersize"}) == ossia::value{vec2(640, 360)});
    };
    check();

    // What a switch to another document and back does
    plug.setConnection(false);
    pump_for(50);
    plug.setConnection(true);
    check();

    dev->disconnect();
    pump_for(200);
  });
  if(o.skipped)
    SKIP(o.skipReason);
}

/// What a user tunes on an output, live or in the settings of the device.
struct Tuning
{
  float blend, warp, gain;
  ossia::vec2f position;

  void write(OutputMapping& m) const
  {
    m.windowPosition = {int(position[0]), int(position[1])};
    m.blendLeft.width = blend;
    m.cornerWarp.topLeft = {warp, warp};
    m.color.gain = {gain, gain, gain};
  }

  std::vector<std::pair<QStringList, ossia::value>> values() const
  {
    return {
        {{"0", "position"}, position},
        {{"0", "blend", "left", "width"}, blend},
        {{"0", "warp", "tl"}, ossia::vec2f{warp, warp}},
        {{"0", "color", "gain"}, ossia::vec3f{gain, gain, gain}}};
  }

  void check(score::Document& doc, const QString& name) const
  {
    pump_for(200);
    auto& plug = doc.context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = dynamic_cast<WindowDevice*>(plug.list().findDevice(name));
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    for(const auto& [path, value] : values())
    {
      INFO(path.join('/').toStdString());
      CHECK(explorerValue(plug, name, path) == value);
      auto* p = param(*dev->getDevice(), ('/' + path.join('/')).toUtf8().constData());
      REQUIRE(p);
      CHECK(p->value() == value);
    }
    auto* node = sinkOf<score::gfx::MultiWindowNode>(*dev->getDevice());
    REQUIRE(node);
    const auto& m = node->mappings()[0];
    CHECK(m.blendLeft.width == blend);
    CHECK(m.cornerWarp.topLeft == QPointF(warp, warp));
    CHECK(m.color.gain[0] == gain);
    REQUIRE(node->windowOutputs()[0].window);
    CHECK(node->windowOutputs()[0].window->position() == QPoint(position[0], position[1]));
  }

  /// In both formats, then after a switch to another document and back.
  void checkSaved(const score::GUIApplicationContext& ctx, score::Document& doc,
                  const QString& name) const
  {
    for(auto reload : {&score::test::reload_via_json, &score::test::reload_via_bytes})
    {
      auto* loaded = reload(ctx, doc, "reloaded");
      REQUIRE(loaded);
      check(*loaded, name);
    }
    ctx.docManager.setCurrentDocument(ctx, &doc);
    check(doc, name);
  }
};

TEST_CASE(
    "Multi-window device: values set live, or in the settings while it is disconnected, "
    "are saved",
    "[gfx][window][device][load]")
{
  Outcome o;
  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs.resize(1);
    ws.outputs[0].windowSize = {160, 120};
    Tuning{0.f, 0.f, 1.f, {20, 40}}.write(ws.outputs[0]);
    plug.updateProxy.loadDevice(Device::Node{makeSettings(ws, "Tuned"), nullptr});
    pump_for(200);

    const Tuning live{0.25f, 0.125f, 0.5f, {60, 80}};
    for(const auto& [path, value] : live.values())
    {
      // As an edit in the explorer does
      const State::Address addr{"Tuned", path};
      plug.updateProxy.updateRemoteValue(addr, value);
      plug.updateProxy.updateLocalValue(State::AddressAccessor{addr}, value);
    }
    live.check(*doc, "Tuned");
    live.checkSaved(ctx, *doc, "Tuned");

    // Disconnected, given other settings, then saved
    const Tuning edited{0.5f, 0.0625f, 0.75f, {100, 60}};
    edited.write(ws.outputs[0]);
    plug.list().findDevice("Tuned")->disconnect();
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Explorer::Command::UpdateDeviceSettings{
            plug, "Tuned", makeSettings(ws, "Tuned")});
    edited.checkSaved(ctx, *doc, "Tuned");
  });
  if(o.skipped)
    SKIP(o.skipReason);
}

TEST_CASE(
    "Multi-window device: settings applied in place are saved",
    "[gfx][window][device][load]")
{
  Outcome o;
  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    const ossia::vec2f position{20, 40};
    const Tuning first{0.f, 0.f, 1.f, position}, second{0.25f, 0.125f, 0.5f, position};
    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs.resize(1);
    ws.outputs[0].windowSize = {160, 120};
    first.write(ws.outputs[0]);
    plug.updateProxy.loadDevice(Device::Node{makeSettings(ws, "InPlace"), nullptr});
    pump_for(200);
    auto instance = [&] {
      auto* dev = dynamic_cast<WindowDevice*>(plug.list().findDevice("InPlace"));
      return sinkOf<score::gfx::MultiWindowNode>(*dev->getDevice())->instance;
    };
    const auto before = instance();

    second.write(ws.outputs[0]);
    ws.canvas.projection = CanvasProjection::Equirectangular;
    CommandDispatcher<>{doc->context().commandStack}.submit(
        new Explorer::Command::UpdateDeviceSettings{
            plug, "InPlace", makeSettings(ws, "InPlace")});
    CHECK(instance() == before);
    // No event is processed between the edit and the save
    CHECK(explorerValue(plug, "InPlace", {"canvas", "projection"}) == ossia::value{1});
    second.checkSaved(ctx, *doc, "InPlace");

    doc->commandStack().undo();
    CHECK(explorerValue(plug, "InPlace", {"canvas", "projection"}) == ossia::value{0});
    first.checkSaved(ctx, *doc, "InPlace");
    doc->commandStack().redo();
    second.checkSaved(ctx, *doc, "InPlace");
  });
  if(o.skipped)
    SKIP(o.skipReason);
}

TEST_CASE(
    "Multi-window device: a project moved to another folder uses the maps in it",
    "[gfx][window][device][calibration][load]")
{
  Outcome o;
  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    QTemporaryDir dir;
    REQUIRE(dir.isValid());
    const QString root = QFileInfo{dir.path()}.canonicalFilePath();
    const QString before = root + "/before", after = root + "/after";
    REQUIRE(QDir{root}.mkpath("before"));
    {
      score::gfx::FloatImage img;
      img.width = img.height = 4;
      img.channels = 1;
      img.data.assign(16, 0.5f);
      REQUIRE(score::gfx::writePFM(before + "/room.alpha.pfm", img));
      QFile f{before + "/room.json"};
      REQUIRE(f.open(QIODevice::WriteOnly));
      f.write("{}");
    }

    auto* doc = score::test::new_document(ctx);
    REQUIRE(doc);
    REQUIRE(ctx.docManager.saveDocumentAs(*doc, before + "/project.score"));
    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs.resize(1);
    ws.outputs[0].windowSize = {160, 120};
    ws.outputs[0].maps.calibration = "<PROJECT>:room.json";
    ws.outputs[0].maps.alpha = "<PROJECT>:room.alpha.pfm";
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    plug.updateProxy.loadDevice(Device::Node{makeSettings(ws, "Moved"), nullptr});
    pump_for(200);
    const QStringList path{"0", "maps", "alpha"};
    REQUIRE(
        explorerValue(plug, "Moved", path)
        == ossia::value{QString(before + "/room.alpha.pfm").toStdString()});
    REQUIRE(ctx.docManager.saveDocument(*doc));
    plug.list().findDevice("Moved")->disconnect();
    REQUIRE(QDir{root}.rename("before", "after"));

    auto* loaded = ctx.docManager.loadFile(ctx, after + "/project.score");
    REQUIRE(loaded);
    auto& moved = loaded->context().plugin<Explorer::DeviceDocumentPlugin>();
    auto* dev = dynamic_cast<WindowDevice*>(moved.list().findDevice("Moved"));
    REQUIRE(dev);
    REQUIRE(dev->getDevice());
    auto* node = sinkOf<score::gfx::MultiWindowNode>(*dev->getDevice());
    REQUIRE(node);
    pump_for(200);
    pump_until([&] { return !node->mapsLoading(); }, 10000);
    CHECK(node->mappings()[0].maps.alpha == after + "/room.alpha.pfm");
    CHECK(node->mappings()[0].maps.calibration == after + "/room.json");
    CHECK(node->windowOutputs()[0].alphaMap);
    CHECK(
        explorerValue(moved, "Moved", path)
        == ossia::value{QString(after + "/room.alpha.pfm").toStdString()});
  });
  if(o.skipped)
    SKIP(o.skipReason);
}


TEST_CASE("Multi-window device canvas projection and orientation", "[gfx][window][device]")
{
  Outcome o;
  bool connected{};
  Gfx::CanvasLayout initial, pushed;
  std::vector<float> initialParam;

  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    auto* doc = score::test::new_document(ctx);
    if(!doc)
    {
      o = {true, "no document delegate"};
      return;
    }

    OutputMapping m;
    m.windowPosition = {20, 40};
    m.windowSize = {192, 144};
    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs = {m};
    ws.canvas.projection = CanvasProjection::Equirectangular;
    ws.canvas.orientation = {10.f, 20.f, 30.f};

    WindowDevice dev{makeSettings(ws, "MultiWinCanvas"), doc->context()};
    if(!dev.reconnect())
    {
      o = {true, "the multi-window device could not connect"};
      return;
    }
    connected = true;
    auto* d = dev.getDevice();
    REQUIRE(d != nullptr);
    pump_for(400);
    auto* node = sinkOf<score::gfx::MultiWindowNode>(*d);
    REQUIRE(node);
    initial = node->canvasLayout();
    if(auto* p = param(*d, "/canvas/orientation"))
    {
      const auto val = p->value();
      if(auto v = val.target<ossia::vec3f>())
        initialParam = {(*v)[0], (*v)[1], (*v)[2]};
    }

    push(param(*d, "/canvas/orientation"), ossia::vec3f{0.f, 90.f, -5.f});
    push(param(*d, "/canvas/viewer"), ossia::vec3f{0.5f, 1.6f, 0.f});
    push(param(*d, "/canvas/projection"), 0);
    pushed = node->canvasLayout();

    dev.disconnect();
    pump_for(200);
  });

  if(o.skipped)
    SKIP(o.skipReason);
  REQUIRE(connected);
  CHECK(initial.projection == CanvasProjection::Equirectangular);
  CHECK(initial.orientation == std::array<float, 3>{10.f, 20.f, 30.f});
  CHECK(initialParam == std::vector<float>{10.f, 20.f, 30.f});
  CHECK(pushed.projection == CanvasProjection::None);
  CHECK(pushed.orientation == std::array<float, 3>{0.f, 90.f, -5.f});
  CHECK(pushed.viewer == std::array<float, 3>{0.5f, 1.6f, 0.f});
}

TEST_CASE(
    "Multi-window device takes processing changes without a reconnect",
    "[gfx][window][device]")
{
  Outcome o;
  bool connected{};
  uint64_t before{}, afterProcessing{}, afterResize{};
  float gain{}, gainParam{};
  int projectionParam{-1};
  bool linear{};
  Gfx::CanvasProjection projection{};

  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    auto* doc = score::test::new_document(ctx);
    if(!doc)
    {
      o = {true, "no document delegate"};
      return;
    }
    OutputMapping m;
    m.windowPosition = {20, 40};
    m.windowSize = {192, 144};
    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs = {m, m};
    ws.outputs[1].windowPosition = {240, 40};

    WindowDevice dev{makeSettings(ws, "MultiWinLive"), doc->context()};
    if(!dev.reconnect())
    {
      o = {true, "the multi-window device could not connect"};
      return;
    }
    connected = true;
    pump_for(300);
    if(auto* n = sinkOf<score::gfx::MultiWindowNode>(*dev.getDevice()))
      before = n->instance;

    auto ws2 = ws;
    ws2.outputs[1].color.gain = {0.25f, 0.25f, 0.25f};
    ws2.outputs[1].color.linearBlend = true;
    ws2.outputs[0].blendRight = {0.2f, 2.2f};
    ws2.canvas.projection = CanvasProjection::Equirectangular;
    dev.updateSettings(makeSettings(ws2, "MultiWinLive"));
    pump_for(100);
    if(auto* n = sinkOf<score::gfx::MultiWindowNode>(*dev.getDevice()))
    {
      afterProcessing = n->instance;
      gain = n->windowOutputs()[1].color.gain[0];
      linear = n->mappings()[1].color.linearBlend;
      projection = n->canvasLayout().projection;
    }
    if(auto* p = param(*dev.getDevice(), "/1/color/gain"))
      gainParam = ossia::convert<ossia::vec3f>(p->value())[0];
    if(auto* p = param(*dev.getDevice(), "/canvas/projection"))
      projectionParam = ossia::convert<int>(p->value());

    auto ws3 = ws2;
    ws3.outputs[0].windowSize = {160, 120};
    dev.updateSettings(makeSettings(ws3, "MultiWinLive"));
    pump_for(300);
    if(auto* n = sinkOf<score::gfx::MultiWindowNode>(*dev.getDevice()))
      afterResize = n->instance;

    dev.disconnect();
    pump_for(200);
  });

  if(o.skipped)
    SKIP(o.skipReason);
  REQUIRE(connected);
  REQUIRE(before);
  CHECK(afterProcessing == before);
  CHECK(gain == Approx(0.25f));
  CHECK(gainParam == Approx(0.25f));
  CHECK(projectionParam == 1);
  CHECK(linear);
  CHECK(projection == CanvasProjection::Equirectangular);
  CHECK(afterResize);
  CHECK(afterResize != before);
}

TEST_CASE(
    "Multi-window device: maps assigned by an Update a device command, undone and redone, "
    "reach the running outputs",
    "[gfx][window][device][calibration]")
{
  Outcome o;
  bool connected{};
  uint64_t first{}, last{};
  int alphaAssigned{-1}, alphaUndone{-1}, alphaRedone{-1};
  std::string paramAssigned, paramUndone, paramRedone;
  float gainUndone{-1.f}, gainRedone{-1.f};

  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString base = dir.filePath("room");
  {
    score::gfx::FloatImage img;
    img.width = img.height = 4;
    img.channels = 1;
    img.data.assign(16, 0.5f);
    REQUIRE(score::gfx::writePFM(base + ".alpha.pfm", img));
    QFile f{base + ".json"};
    REQUIRE(f.open(QIODevice::WriteOnly));
    f.write("{}");
  }

  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    auto* doc = score::test::new_document(ctx);
    if(!doc)
    {
      o = {true, "no document delegate"};
      return;
    }
    auto& plug = doc->context().plugin<Explorer::DeviceDocumentPlugin>();
    OutputMapping m;
    m.windowPosition = {20, 40};
    m.windowSize = {160, 120};
    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs = {m};
    auto submit = [&](score::Command* c) {
      CommandDispatcher<>{doc->context().commandStack}.submit(c);
    };
    submit(new Explorer::Command::LoadDevice{plug, makeSettings(ws, "MultiWinUndo")});
    pump_for(400);
    auto* dev = dynamic_cast<WindowDevice*>(plug.list().findDevice("MultiWinUndo"));
    if(!dev || !dev->getDevice())
    {
      o = {true, "the multi-window device could not connect"};
      return;
    }
    connected = true;
    auto shown = [&](QStringList path) { return explorerValue(plug, "MultiWinUndo", path); };
    const ossia::value white{ossia::vec3f{1.f, 1.f, 1.f}}, half{ossia::vec3f{0.5f, 0.5f, 0.5f}};
    const ossia::value alphaPath{QString(base + ".alpha.pfm").toStdString()},
        none{std::string{}};
    auto node = [&] { return sinkOf<score::gfx::MultiWindowNode>(*dev->getDevice()); };
    auto settle = [&] {
      pump_until([&] { return node() && !node()->mapsLoading(); }, 10000);
      pump_for(100);
    };
    auto alpha = [&] {
      auto* n = node();
      return n && n->windowOutputs()[0].alphaMap ? n->windowOutputs()[0].alphaMap->width : 0;
    };
    auto alphaParam = [&] {
      auto* p = param(*dev->getDevice(), "/0/maps/alpha");
      return p ? ossia::convert<std::string>(p->value()) : std::string{};
    };
    first = node() ? node()->instance : 0;

    auto ws2 = ws;
    applyCalibration(ws2.outputs[0].maps, base + ".json");
    ws2.outputs[0].color.gain = {0.5f, 0.5f, 0.5f};
    ws2.canvas.projection = CanvasProjection::Equirectangular;
    submit(new Explorer::Command::UpdateDeviceSettings{
        plug, "MultiWinUndo", makeSettings(ws2, "MultiWinUndo")});
    settle();
    alphaAssigned = alpha();
    paramAssigned = alphaParam();
    CHECK(shown({"0", "maps", "alpha"}) == alphaPath);
    CHECK(shown({"0", "color", "gain"}) == half);
    CHECK(shown({"canvas", "projection"}) == ossia::value{1});

    doc->commandStack().undo();
    settle();
    alphaUndone = alpha();
    paramUndone = alphaParam();
    CHECK(shown({"0", "maps", "alpha"}) == none);
    CHECK(shown({"0", "color", "gain"}) == white);
    CHECK(shown({"canvas", "projection"}) == ossia::value{0});
    if(auto* p = param(*dev->getDevice(), "/0/color/gain"))
      gainUndone = ossia::convert<ossia::vec3f>(p->value())[0];

    doc->commandStack().redo();
    settle();
    alphaRedone = alpha();
    paramRedone = alphaParam();
    CHECK(shown({"0", "maps", "alpha"}) == alphaPath);
    CHECK(shown({"0", "color", "gain"}) == half);
    if(auto* p = param(*dev->getDevice(), "/0/color/gain"))
      gainRedone = ossia::convert<ossia::vec3f>(p->value())[0];
    last = node() ? node()->instance : 0;
    dev->disconnect();
    pump_for(200);
  });

  if(o.skipped)
    SKIP(o.skipReason);
  REQUIRE(connected);
  CHECK(first != 0);
  CHECK(last == first);
  CHECK(alphaAssigned == 4);
  CHECK(paramAssigned == QString(base + ".alpha.pfm").toStdString());
  CHECK(alphaUndone == 0);
  CHECK(paramUndone.empty());
  CHECK(gainUndone == Approx(1.f));
  CHECK(alphaRedone == 4);
  CHECK(paramRedone == paramAssigned);
  CHECK(gainRedone == Approx(0.5f));
}

TEST_CASE("Multi-window device follows its points map on disk", "[gfx][window][device][points]")
{
  Outcome o;
  bool connected{};
  int atStart{}, afterRewrite{};
  QTemporaryDir dir;
  REQUIRE(dir.isValid());
  const QString path = dir.filePath("wall.points.pfm");
  auto write = [&](int size) {
    score::gfx::FloatImage img;
    img.width = img.height = size;
    img.channels = 3;
    img.data.assign(std::size_t(size) * size * 3, -1.f);
    REQUIRE(score::gfx::writePFM(path, img));
  };
  write(4);

  run_in_gui_app([&](const score::GUIApplicationContext& ctx) {
    if(!can_present())
    {
      o = {true, "no windowing system able to expose a native window"};
      return;
    }
    auto* doc = score::test::new_document(ctx);
    if(!doc)
    {
      o = {true, "no document delegate"};
      return;
    }
    OutputMapping m;
    m.windowPosition = {20, 40};
    m.windowSize = {160, 120};
    m.maps.points = path;
    WindowSettings ws;
    ws.mode = WindowMode::MultiWindow;
    ws.outputs = {m};
    WindowDevice dev{makeSettings(ws, "MultiWinPoints"), doc->context()};
    if(!dev.reconnect())
    {
      o = {true, "the multi-window device could not connect"};
      return;
    }
    connected = true;
    pump_for(400);
    auto* node = sinkOf<score::gfx::MultiWindowNode>(*dev.getDevice());
    REQUIRE(node);
    auto width = [&] {
      const auto& p = node->windowOutputs()[0].pointsMap;
      return p ? p->width : 0;
    };
    atStart = width();
    QFile::remove(path);
    pump_for(50);
    write(8);
    pump_until([&] { return width() == 8; }, 5000);
    afterRewrite = width();
    dev.disconnect();
    pump_for(200);
  });
  if(o.skipped)
    SKIP(o.skipReason);
  REQUIRE(connected);
  CHECK(atStart == 4);
  CHECK(afterRewrite == 8);
}
