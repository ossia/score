#pragma once
#include <QString>

#include <score_plugin_gfx_export.h>

class QWidget;

namespace Gfx
{
struct ShadertoyImport
{
  QString path;
  QString error;
};

SCORE_PLUGIN_GFX_EXPORT
QString shadertoyFileName(const QString& name);

SCORE_PLUGIN_GFX_EXPORT
ShadertoyImport
importShadertoy(const QString& code, const QString& name, const QString& folder);

SCORE_PLUGIN_GFX_EXPORT
QString shadertoyImportFolder();

void showShadertoyImportDialog(QWidget* parent);
}
