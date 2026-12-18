#pragma once
#include <score_plugin_library_export.h>
class QString;
class QWidget;

namespace Library::Preview
{
//! Selection-scoped; no document, transport or playback device required.
SCORE_PLUGIN_LIBRARY_EXPORT
QWidget* makeLocalPreview(const QString& path, QWidget* parent);
}
