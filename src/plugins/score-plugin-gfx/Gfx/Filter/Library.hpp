#pragma once
#include <score_plugin_gfx_export.h>
#include <Process/Drop/ProcessDropHandler.hpp>

#include <Library/LibraryInterface.hpp>
#include <Library/ProcessesItemModel.hpp>

namespace Device
{
class DeviceList;
}
namespace State
{
struct Address;
}

namespace Gfx::Filter
{
class LibraryHandler final : public Library::LibraryInterface
{
  SCORE_CONCRETE("e62ed6f6-a2c1-4d27-a9c3-1c3bc576bfeb")

  QSet<QString> acceptedFiles() const noexcept override;

  void setup(Library::ProcessesItemModel& model, const score::GUIApplicationContext& ctx)
      override;

  std::optional<Library::ProcessEntry> scanPath(std::string_view path) override;
  QWidget* previewWidget(const QString& path, QWidget* parent) const noexcept override;
  QWidget*
  previewWidget(const Process::Preset& path, QWidget* parent) const noexcept override;

  Library::CategoryPaths categories;
};

class SCORE_PLUGIN_GFX_EXPORT DropHandler final : public Process::ProcessDropHandler
{
  SCORE_CONCRETE("d1e16bba-4c53-4d24-8b6b-71b94daef68d")

  QSet<QString> mimeTypes() const noexcept override;
  QSet<QString> fileExtensions() const noexcept override;
  bool accepts(const score::FilePath& path) const noexcept override;
  UuidKey<Process::ProcessModel> processKey() const noexcept override;
  void dropPath(
      std::vector<ProcessDrop>&, const score::FilePath& data,
      const score::DocumentContext& ctx) const noexcept override;

  void dropCustom(
      std::vector<ProcessDrop>& drops, const QMimeData& mime,
      const score::DocumentContext& ctx) const override;
};

struct SCORE_PLUGIN_GFX_TEST_EXPORT VideoTextureDropHandler
    : public Process::ProcessDropHandler
{
  SCORE_CONCRETE("e9bf6cf8-c872-4638-b98a-ed76edc8e2dd")

public:
  QSet<QString> mimeTypes() const noexcept override;

  bool create(
      std::vector<ProcessDrop>& drops, const std::vector<State::Address>& addresses,
      const Device::DeviceList& devicelist) const;

  bool isTexture(const State::Address& addr, const Device::DeviceList& devicelist) const noexcept;

  //! Whether the address names something that a texture is sent *to* -- a
  //! window, a pipewire video out -- rather than one it is read from.
  bool isTextureSink(
      const State::Address& addr, const Device::DeviceList& devicelist) const noexcept;

  void dropCustom(
      std::vector<ProcessDrop>& drops, const QMimeData& mime,
      const score::DocumentContext& ctx) const noexcept final override;
};

}
