#pragma once

// A live score application driven over its OSC control port one command at a
// time: each step waits for what it needs to have happened (a line of the
// application's log, a script that has returned, a picture that is there and no
// longer changes) and not for a fixed time. How long the application takes to
// start, load an asset or draw a frame depends on the load of the machine; the
// limits below are only there so that a step which never happens ends the test.

#include <score_test/ControlPorts.hpp>

#include <QByteArray>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <regex>
#include <string>

namespace score::test::app
{

class session
{
public:
  //! The longest a single step may take.
  static constexpr int limit_ms = 120000;

  ~session()
  {
    if(m_process.state() != QProcess::NotRunning)
    {
      m_process.kill();
      m_process.waitForFinished(5000);
    }
  }

  //! Starts \p binary on control ports of its own.
  bool start(const QString& binary, const QStringList& args, QProcessEnvironment env)
  {
    m_ports = control_ports::pick();
    if(!m_ports)
      return false;
    m_ports.apply(env);
    m_process.setProcessEnvironment(env);
    m_process.setProcessChannelMode(QProcess::MergedChannels);
    m_process.start(binary, args);
    return m_process.waitForStarted(30000);
  }

  bool running() const { return m_process.state() == QProcess::Running; }

  //! stdout and stderr so far.
  const QByteArray& log() const { return m_log; }

  //! Reads the application's output until \p done() holds. False when the limit
  //! passed or the application ended first.
  template <typename F>
  bool wait_until(F&& done, int limit = limit_ms)
  {
    QElapsedTimer t;
    t.start();
    for(;;)
    {
      // Before the read: what a process wrote just before it ended counts.
      const bool alive = running();
      m_process.waitForReadyRead(20);
      m_log += m_process.readAll();
      if(done())
        return true;
      if(!alive || t.elapsed() >= limit)
        return false;
    }
  }

  //! Waits for \p text in the log, from the position \p from on.
  bool wait_for(const QByteArray& text, qsizetype from = 0, int limit = limit_ms)
  {
    return wait_until([&] { return m_log.indexOf(text, from) >= 0; }, limit);
  }

  //! Runs \p js in the console engine, whose globals are those of the --script,
  //! and waits until it has returned. False when it threw or did not return.
  bool run(const QByteArray& js, int limit = limit_ms)
  {
    const QByteArray id = QByteArray::number(++m_commands) + ';';
    const QByteArray returned = "SESSION-RETURNED " + id, threw = "SESSION-THREW " + id;
    const auto from = m_log.size();
    m_ports.send(
        "/script", "try { " + js + "; console.log('" + returned
                       + "'); } catch(e) { console.log('" + threw + " ' + e); }");
    wait_until(
        [&] { return m_log.indexOf(returned, from) >= 0 || m_log.indexOf(threw, from) >= 0; },
        limit);
    return m_log.indexOf(returned, from) >= 0;
  }

  //! Renders some frames of the window device \p device and reads back the last
  //! one, through the file \p scratch. Null when the device wrote none.
  QImage grab(const QByteArray& device, const QString& scratch, int limit = limit_ms)
  {
    QFile::remove(scratch);
    QImage im;
    if(run("Score.device('" + device + "').grabFrame(4, '" + scratch.toUtf8() + "')", limit))
      im = QImage{scratch};
    QFile::remove(scratch);
    return im;
  }

  //! Grabs the window device \p device until \p drawn(image) holds and
  //! \p same(previous, image) says that two grabs in a row show one picture:
  //! an asset lands from a loader thread some frames after play. Returns the
  //! last grab, null when there was none; \p settled tells whether it held.
  template <typename Drawn, typename Same>
  QImage wait_for_picture(
      const QByteArray& device, const QString& scratch, Drawn&& drawn, Same&& same,
      bool* settled = nullptr, int limit = limit_ms)
  {
    QImage last;
    bool lastDrawn = false;
    if(settled)
      *settled = false;
    QElapsedTimer t;
    t.start();
    while(running() && t.elapsed() < limit)
    {
      const QImage now = grab(device, scratch, int(limit - t.elapsed()));
      const bool nowDrawn = !now.isNull() && drawn(now);
      const bool done = nowDrawn && lastDrawn && same(last, now);
      if(!now.isNull())
        last = now;
      lastDrawn = nowDrawn;
      if(done)
      {
        if(settled)
          *settled = true;
        break;
      }
      // The application's own events, the loader's result among them.
      wait_until([] { return false; }, 50);
    }
    return last;
  }

  //! Sends a last \p address message and waits for the application to end.
  void send(const QByteArray& address, const QByteArray& arg) { m_ports.send(address, arg); }

  bool finish(int limit = limit_ms)
  {
    wait_until([this] { return !running(); }, limit);
    const bool ended = !running();
    if(!ended)
    {
      m_process.kill();
      m_process.waitForFinished(5000);
    }
    m_log += m_process.readAll();
    return ended && m_process.exitStatus() == QProcess::NormalExit;
  }

  int exit_code() const { return m_process.exitCode(); }

private:
  control_ports m_ports;
  QProcess m_process;
  QByteArray m_log;
  int m_commands{};
};

//! The application ran on an OpenGL below the GLSL version that has storage
//! buffers (4.30, ES 3.10), which the scene chain cannot be compiled for: the
//! "RHI device: backend=OpenGL" line of RenderList.cpp and the
//! "Available GL context: <major> <minor> <glsl> <type>" line of OpenGL.cpp.
inline bool gl_without_storage_buffers(const QString& log)
{
  if(!log.contains("RHI device: backend=OpenGL"))
    return false;
  static const std::regex re{
      "Available GL context:\\s+\\d+ \\d+ (\\d+) QSurfaceFormat::OpenGL(ES)?"};
  const std::string s = log.toStdString();
  std::smatch m;
  if(!std::regex_search(s, m, re))
    return false;
  return std::stol(m[1].str()) < (m[2].matched ? 310 : 430);
}

//! More than one colour in the picture: something was drawn over the clear.
inline bool has_content(const QImage& im)
{
  if(im.isNull())
    return false;
  const QRgb first = im.pixel(0, 0);
  for(int y = 0; y < im.height(); y++)
    for(int x = 0; x < im.width(); x++)
      if(im.pixel(x, y) != first)
        return true;
  return false;
}

inline bool same_picture(const QImage& a, const QImage& b)
{
  return a == b;
}

}
