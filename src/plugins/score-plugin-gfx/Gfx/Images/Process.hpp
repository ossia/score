#pragma once
#include <Process/Dataflow/Port.hpp>
#include <Process/Drop/ProcessDropHandler.hpp>
#include <Process/GenericProcessFactory.hpp>
#include <Process/Process.hpp>

#include <Gfx/CommandFactory.hpp>
#include <Gfx/Graph/ImageNode.hpp>
#include <Gfx/Images/Metadata.hpp>
#include <Library/LibraryInterface.hpp>

#include <score/command/PropertyCommand.hpp>
#include <score/tools/FileWatch.hpp>

#include <ossia/detail/hash_map.hpp>

#include <score_plugin_gfx_export.h>

namespace Gfx
{
SCORE_PLUGIN_GFX_TEST_EXPORT std::vector<score::gfx::Image>
getImages(const ossia::value& val, const score::DocumentContext& ctx);
SCORE_PLUGIN_GFX_TEST_EXPORT ossia::value
fromImageSet(const std::span<score::gfx::Image>& images);
SCORE_PLUGIN_GFX_TEST_EXPORT void releaseImages(std::vector<score::gfx::Image>& imgs);

struct SCORE_PLUGIN_GFX_TEST_EXPORT ImageCache
{
public:
  std::optional<score::gfx::Image> acquire(const QString& path);
  void release(score::gfx::Image&& img);

  static ImageCache& instance() noexcept;

private:
  ossia::hash_map<QString, std::pair<int, score::gfx::Image>> m_images;
};
}
W_REGISTER_ARGTYPE(score::gfx::Image)

namespace Gfx::Images
{
class SCORE_PLUGIN_GFX_EXPORT Model final : public Process::ProcessModel
{
  SCORE_SERIALIZE_FRIENDS
  PROCESS_METADATA_IMPL(Gfx::Images::Model)
  W_OBJECT(Model)

public:
  Model(const TimeVal& duration, const Id<Process::ProcessModel>& id, QObject* parent);

  template <typename Impl>
  Model(Impl& vis, QObject* parent)
      : Process::ProcessModel{vis, parent}
  {
    vis.writeTo(*this);
  }

  ~Model() override;

  void mapExternalFiles(Process::ExternalFileMap& map) override;

  const std::vector<score::gfx::Image>& images() const noexcept
  {
    return m_currentImages;
  }

  //! The first one that is not found, as it is written in the list.
  const QString& missingImage() const noexcept { return m_missingImage; }

  //std::vector<score::gfx::Image> images() const noexcept;
  //void setImages(const std::vector<score::gfx::Image>& f);
  //  void imagesChanged() W_SIGNAL(imagesChanged);
  //  PROPERTY(
  //      std::vector<score::gfx::Image>,
  //      images READ images WRITE setImages NOTIFY imagesChanged)
  //
private:
  void on_imagesChanged(const ossia::value& v);
  void watchMissingImage();
  //! Deserialization tail: upgrade old port lists, reconnect the image-list
  //! port (writePorts rebuilds every port, severing the constructor's
  //! connection) and refresh the Index domain.
  void finishLoad();
  QString prettyName() const noexcept override;
  std::vector<score::gfx::Image> m_currentImages;
  QString m_missingImage;
  score::MissingFile m_missing;
};

//! Suffixes this Qt build can actually decode (built-ins + linked plugins).
SCORE_PLUGIN_GFX_EXPORT const QSet<QString>& supportedImageExtensions();

using ProcessFactory = Process::ProcessFactory_T<Gfx::Images::Model>;

class LibraryHandler final : public Library::LibraryInterface
{
  SCORE_CONCRETE("0916759f-a5f6-4870-a96b-4e1e5efe5885")

  QSet<QString> acceptedFiles() const noexcept override;
};

class DropHandler final : public Process::ProcessDropHandler
{
  SCORE_CONCRETE("f37aa176-d8be-45bc-b833-d014efba6157")
public:
  QSet<QString> mimeTypes() const noexcept override;
  QSet<QString> fileExtensions() const noexcept override;
  void dropCustom(
      std::vector<ProcessDrop>& drops, const QMimeData& data,
      const score::DocumentContext& ctx) const noexcept override;
};

}
