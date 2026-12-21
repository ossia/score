#pragma once
#include <QString>
#include <score_plugin_library_export.h>

#include <functional>

class QWidget;
namespace Library
{
//! Open a nonblocking text export. A cancelled dialog writes nothing.
SCORE_PLUGIN_LIBRARY_EXPORT void saveMediaCredits(
    QWidget* parent, const QString& suggestedFile, const QString& text,
    std::function<void(QString path, QString error)> finished);
}
