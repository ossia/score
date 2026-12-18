#pragma once
#include <score_plugin_library_export.h>

class QWidget;
namespace score { struct GUIApplicationContext; }

namespace Library
{
SCORE_PLUGIN_LIBRARY_EXPORT QWidget*
makeModelBrowser(const score::GUIApplicationContext&, QWidget* parent);
}
