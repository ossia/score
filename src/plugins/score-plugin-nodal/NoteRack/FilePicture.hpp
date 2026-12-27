#pragma once
#include <QString>

#include <memory>

class QBrush;
class QPainter;
class QRectF;
namespace Media
{
struct AudioFile;
}
namespace NoteRack
{
//! The waveform of a sound file, whole, for where it is drawn small.
class FilePicture
{
public:
  //! At once: false if there will be more to draw soon.
  bool paint(
      QPainter& p, const QString& absolutePath, const QRectF& rect, const QBrush& brush);

private:
  QString m_path;
  std::shared_ptr<Media::AudioFile> m_file;
};
}
