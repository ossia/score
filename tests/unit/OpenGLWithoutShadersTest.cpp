#include <score/gfx/OpenGL.hpp>

#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QSurfaceFormat>

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <dlfcn.h>

// Takes the place of libGL's for Qt's GLX integration: no shader entry points,
// as with the "GDI Generic" OpenGL 1.1 of Windows without a graphics driver.
extern "C" __attribute__((visibility("default"))) void (*glXGetProcAddress(
    const unsigned char* name))()
{
  if(std::strstr(reinterpret_cast<const char*>(name), "Shader"))
    return nullptr;

  using function = void (*(*)(const unsigned char*))();
  static const auto real = reinterpret_cast<function>(
      dlsym(dlopen("libGL.so.1", RTLD_LAZY), "glXGetProcAddressARB"));
  return real ? real(name) : nullptr;
}

TEST_CASE("the OpenGL probe works on a context without shaders", "[unit][gfx]")
{
  qputenv("QT_QPA_PLATFORM", "xcb");
  qputenv("QT_XCB_GL_INTEGRATION", "xcb_glx");
  qputenv("LIBGL_ALWAYS_SOFTWARE", "1");
  qputenv("__GLX_VENDOR_LIBRARY_NAME", "mesa");
  qputenv("MESA_GL_VERSION_OVERRIDE", "1.1");
  if(qEnvironmentVariableIsEmpty("DISPLAY"))
    SKIP("needs an X server");

  int argc = 1;
  char name[] = "test";
  char* argv[] = {name, nullptr};
  QGuiApplication app{argc, argv};

  {
    QOffscreenSurface surface;
    surface.create();
    QOpenGLContext ctx;
    if(!ctx.create() || !ctx.makeCurrent(&surface))
      SKIP("no GLX context");
    if(ctx.format().majorVersion() >= 2 || ctx.getProcAddress("glCreateShader"))
      SKIP("this OpenGL cannot pass for one without shaders");
  }

  CHECK_FALSE(score::openGLCompilesMultiviewShaders());

  score::pinDefaultOpenGLFormat();
  CHECK(QSurfaceFormat::defaultFormat().majorVersion() == 1);
}
