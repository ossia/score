#pragma once

// A sound file the document plays goes away, as it does when a drive is
// unplugged or another program deletes it.

#include <Media/MediaFileHandle.hpp>
#include <Media/Sound/SoundModel.hpp>

#include <core/document/Document.hpp>
#include <core/document/DocumentModel.hpp>

#include <QFile>
#include <QFileInfo>

#include <memory>

namespace score::test
{

/// Deletes a sound file that sound processes of the document play. Windows
/// does not delete a file mapped in memory, which is how score reads a WAV:
/// there, the processes, their views and the cache let go of it first.
inline bool remove_played_file(score::Document& doc, const QString& path)
{
#if defined(_WIN32)
  const QFileInfo info{path};
  for(auto* sound : doc.model().findChildren<Media::Sound::ProcessModel*>())
    if(QFileInfo{sound->file()->absoluteFileName()} == info)
    {
      sound->file() = std::make_shared<Media::AudioFile>();
      sound->fileChanged();
    }
  Media::AudioFileManager::instance().release(path);
#endif
  return QFile::remove(path);
}
}
