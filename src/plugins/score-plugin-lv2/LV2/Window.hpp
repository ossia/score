#pragma once
#include <LV2/EffectModel.hpp>

#include <score/widgets/PluginWindow.hpp>

#include <verdigris>

namespace LV2
{
//! True if this UI binary links a Qt major version other than the one this
//! process runs: such a UI cannot be loaded in-process (identical mangled
//! symbol names across Qt majors get cross-resolved and corrupt memory).
SCORE_PLUGIN_LV2_TEST_EXPORT
bool uiLinksIncompatibleQt(const QString& binary_path);

//! Whether score shows a UI of this type: 0 if not, 1 as it is, 2 embedded
//! (the result lilv_ui_is_supported wants). An X11 UI is embedded by score
//! itself, a Qt UI is a widget of the Qt this process runs.
unsigned uiSupported(const char* host_type_uri, const char* ui_type_uri);

class X11UiWidget;
class Window final : public score::PluginWindow
{
  W_OBJECT(Window)
public:
  Window(const Model& e, const score::DocumentContext& ctx, QWidget* parent);

  ~Window() override;
  // TODO void resize(int w, int h);
  static bool is_resizable(LilvWorld* world, const LilvUI& ui);

private:
  void resizeEvent(QResizeEvent* event) override;
  void closeEvent(QCloseEvent* event) override;
  void drainUiEvents();
  //! The window takes the size the embedded UI gave itself
  void followUiSize();

  const Model& m_model;
  QWidget* m_widget{};
  X11UiWidget* m_embed{};
  QSize m_uiSize;
  bool m_followUiSize{};
};

using LayerFactory = Process::EffectLayerFactory_T<Model, Window>;
}
