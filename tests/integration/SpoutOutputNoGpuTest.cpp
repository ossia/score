// A Spout output whose graphics API cannot be created. createRenderState then
// hands back the Null QRhi, as it does under QT_QPA_PLATFORM=offscreen on
// Windows where there is no OpenGL at all. The output must stay silent rather
// than drive Spout's OpenGL sender, whose GL entry points were never resolved:
// that was a call through a null function pointer (0xC0000005) on the first
// rendered frame.
//
// Drives the application binary through --script, offscreen.

#include <QTemporaryDir>

#include <catch2/catch_test_macros.hpp>
#include <score_test/AppProcess.hpp>

#include <windows.h>

#include <d3d11.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace app = score::test::app;

TEST_CASE("a Spout output on the Null RHI does not crash", "[integration][gfx][spout]")
{
  if(!app::binary_available())
    SKIP("needs the score binary");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());

  const QByteArray src = R"_(
var isf = "/*{ \"ISFVSN\": \"2\", \"INPUTS\": [] }*/\nvoid main() { gl_FragColor = vec4(0.25, 0.5, 0.75, 1.0); }\n";
Score.createDevice("NoGpuSpout", "ddf45db7-9eaf-453c-8fc0-86ccdf21677c",
                   {"Path": "score-test-no-gpu", "Width": 64, "Height": 64, "Rate": 60});
var s = Score.find("Scenario.1"); if (s) Score.remove(s);
var itv = Score.rootInterval();
var p = Score.createProcess(itv, "74ca45ff-92c9-44a0-8f1a-754dea05ee1b", isf);
if (!p) { console.log("SCENE-ERROR: no shader process"); Qt.exit(9); }
Score.setAddress(Score.outlet(p, 0), "NoGpuSpout:/");
Score.play();
console.log("SPOUT-PLAYING");
Qt.createQmlObject("import QtQml; Timer { interval: 3000; running: true; onTriggered: { Score.stop(); console.log('SPOUT-DONE'); Qt.exit(0); } }", Score, "quitTimer");
)_";

  app::options opts;
  // OpenGL is the API the offscreen platform cannot provide.
  opts.environment.push_back({"QSG_RHI_BACKEND", "opengl"});
  opts.timeout_ms = 120000;
  const auto r = app::run_script(app::write_file(dir, "spout-no-gpu.js", src), opts);
  const QString& log = r.output;
  INFO(log.toStdString());
  REQUIRE(r.finished);
  REQUIRE_FALSE(log.contains("SCENE-ERROR"));
  REQUIRE(log.contains("SPOUT-PLAYING"));
  CHECK_FALSE(r.crashed);
  CHECK(r.exit_code == 0);
  CHECK(log.contains("SPOUT-DONE"));
  CHECK(log.contains("SpoutOutput: no OpenGL"));
}

namespace
{
// What a Spout sender publishes in the file mapping named after it
struct SpoutSharedTextureInfo
{
  uint32_t shareHandle, width, height;
  DWORD format, usage;
  wchar_t description[128];
  uint32_t partnerId;
};

struct SenderPixel
{
  bool found{};
  uint8_t bgra[4]{};
};

//! The centre pixel of the texture a Spout sender shares, read as a receiver
//! does.
SenderPixel readSender(const char* name)
{
  SenderPixel res;
  HANDLE map = OpenFileMappingA(FILE_MAP_READ, FALSE, name);
  if(!map)
    return res;
  SpoutSharedTextureInfo info{};
  if(auto view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, sizeof(info)))
  {
    std::memcpy(&info, view, sizeof(info));
    UnmapViewOfFile(view);
  }
  CloseHandle(map);
  if(!info.shareHandle)
    return res;

  ID3D11Device* dev{};
  ID3D11DeviceContext* ctx{};
  if(FAILED(D3D11CreateDevice(
         nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
         &dev, nullptr, &ctx)))
    return res;
  ID3D11Texture2D* shared{};
  ID3D11Texture2D* staging{};
  if(SUCCEEDED(dev->OpenSharedResource(
         reinterpret_cast<HANDLE>(uintptr_t(info.shareHandle)), __uuidof(ID3D11Texture2D),
         reinterpret_cast<void**>(&shared))))
  {
    D3D11_TEXTURE2D_DESC d{};
    shared->GetDesc(&d);
    D3D11_TEXTURE2D_DESC sd = d;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags = 0;
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    if(SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &staging)))
    {
      ctx->CopyResource(staging, shared);
      D3D11_MAPPED_SUBRESOURCE mp{};
      if(SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mp)))
      {
        auto* px = static_cast<const uint8_t*>(mp.pData) + (d.Height / 2) * mp.RowPitch
                   + (d.Width / 2) * 4;
        std::memcpy(res.bgra, px, 4);
        res.found = true;
        ctx->Unmap(staging, 0);
      }
      staging->Release();
    }
    shared->Release();
  }
  ctx->Release();
  dev->Release();
  return res;
}
}

// The output that fell back to the Null QRhi kept its render state, so that
// changing the graphics API to one that works never created it again: there
// was no sender until the output itself was recreated.
TEST_CASE(
    "a Spout output without a device sends once the graphics API works",
    "[integration][gfx][spout]")
{
  if(!app::binary_available())
    SKIP("needs the score binary");
  if(FAILED(D3D11CreateDevice(
         nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
         nullptr, nullptr, nullptr)))
    SKIP("no Direct3D 11 device");

  QTemporaryDir dir;
  REQUIRE(dir.isValid());

  const QByteArray src = R"_(
var isf = "/*{ \"ISFVSN\": \"2\", \"INPUTS\": [] }*/\nvoid main() { gl_FragColor = vec4(0.25, 0.5, 0.75, 1.0); }\n";
Score.createDevice("SwitchSpout", "ddf45db7-9eaf-453c-8fc0-86ccdf21677c",
                   {"Path": "score-test-api-switch", "Width": 64, "Height": 64, "Rate": 60});
var s = Score.find("Scenario.1"); if (s) Score.remove(s);
var itv = Score.rootInterval();
var p = Score.createProcess(itv, "74ca45ff-92c9-44a0-8f1a-754dea05ee1b", isf);
if (!p) { console.log("SCENE-ERROR: no shader process"); Qt.exit(9); }
Score.setAddress(Score.outlet(p, 0), "SwitchSpout:/");
var gfx = Util.settings("90bc7d6e-94ca-4acc-8f1c-db76185e86f8");
if (!gfx) { console.log("SCENE-ERROR: no graphics settings"); Qt.exit(9); }
var previous = gfx.GraphicsApi;
Score.play();
console.log("SPOUT-PLAYING " + previous);
Qt.createQmlObject("import QtQml; Timer { interval: 1500; running: true; onTriggered: { Util.settings('90bc7d6e-94ca-4acc-8f1c-db76185e86f8').GraphicsApi = 'Direct3D 11'; console.log('SPOUT-SWITCHED'); } }", Score, "switchTimer");
Qt.createQmlObject("import QtQml; Timer { interval: 7000; running: true; onTriggered: { Util.settings('90bc7d6e-94ca-4acc-8f1c-db76185e86f8').GraphicsApi = '" + previous + "'; Score.stop(); console.log('SPOUT-DONE'); Qt.exit(0); } }", Score, "quitTimer");
)_";

  std::atomic_bool stop{false};
  SenderPixel seen;
  std::thread poll{[&] {
    while(!stop.load())
    {
      if(auto px = readSender("score-test-api-switch"); px.found)
      {
        seen = px;
        // The scene has rendered into it
        if(px.bgra[3] == 255)
          return;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
  }};

  app::options opts;
  // Starts on OpenGL, which the offscreen platform cannot provide
  opts.environment.push_back({"QSG_RHI_BACKEND", "opengl"});
  opts.timeout_ms = 120000;
  const auto r = app::run_script(app::write_file(dir, "spout-api-switch.js", src), opts);
  stop = true;
  poll.join();

  const QString& log = r.output;
  INFO(log.toStdString());
  REQUIRE(r.finished);
  REQUIRE_FALSE(log.contains("SCENE-ERROR"));
  REQUIRE(log.contains("SPOUT-SWITCHED"));
  CHECK_FALSE(r.crashed);
  CHECK(r.exit_code == 0);
  CHECK(log.contains("SpoutOutput: no OpenGL"));

  REQUIRE(seen.found);
  INFO(
      "BGRA " << int(seen.bgra[0]) << " " << int(seen.bgra[1]) << " "
              << int(seen.bgra[2]) << " " << int(seen.bgra[3]));
  CHECK(std::abs(int(seen.bgra[0]) - 191) <= 2);
  CHECK(std::abs(int(seen.bgra[1]) - 128) <= 2);
  CHECK(std::abs(int(seen.bgra[2]) - 64) <= 2);
  CHECK(int(seen.bgra[3]) == 255);
}
