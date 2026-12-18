#pragma once
#include <Library/LibraryInterface.hpp>

namespace Media::Sound
{


class LibraryHandler final : public Library::LibraryInterface
{
  SCORE_CONCRETE("7d735f7f-d474-404d-8984-ba627e12f08c")

  QSet<QString> acceptedFiles() const noexcept override
  {
    return {"wav", "mp3", "m4a", "ogg", "flac", "aif",  "aiff", "aifc", "caf",
            "w64", "ape", "wv",  "wma", "aac",  "opus", "ac3",  "dts",  "dtshd"};
  }

  QWidget* previewWidget(const QString& path, QWidget* parent) const noexcept override;
};

}
