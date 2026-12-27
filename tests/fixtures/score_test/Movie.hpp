#pragma once
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace score::test
{
//! A movie made of these ffmpeg arguments in the folder. Empty without ffmpeg.
inline QString movie(const QDir& dir, const QString& name, const QStringList& arguments)
{
  const auto ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
  if(ffmpeg.isEmpty())
    return {};
  const auto file = dir.absoluteFilePath(name);
  QProcess p;
  p.start(ffmpeg, QStringList{"-y", "-v", "error"} + arguments + QStringList{file});
  if(!p.waitForFinished(60000) || p.exitCode() != 0 || QFileInfo{file}.size() == 0)
    return {};
  return file;
}

//! Red and a tone, for a second.
inline QString movieWithSound(const QDir& dir, const QString& name)
{
  return movie(
      dir, name,
      {"-f", "lavfi", "-i", "color=red:s=64x48:r=25:d=1", "-f", "lavfi", "-i",
       "sine=440:r=48000:d=1", "-c:v", "mjpeg", "-pix_fmt", "yuvj420p", "-c:a",
       "pcm_s16le"});
}
}
