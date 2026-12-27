#pragma once
#include <QColor>
#include <QFont>
#include <QRectF>
#include <QString>

#include <functional>
#include <score_lib_process_export.h>

class QGraphicsItem;
class QGraphicsProxyWidget;
class QGraphicsScene;

namespace Process
{
//! That of the text which is edited. By default the one of the headers of a grid.
struct SCORE_LIB_PROCESS_EXPORT EditedText
{
  EditedText();
  EditedText(std::function<QColor()> ground);

  QFont font;
  QColor color;
  //! What the text is on, asked each time it is painted
  std::function<QColor()> ground;
};

//! A line of text typed in an item, in its coordinates: `where` is the place of the
//! text, whose capitals are in the middle. `done` gets it when it is validated or left,
//! and is not called after Escape. The editor deletes itself.
SCORE_LIB_PROCESS_EXPORT QGraphicsProxyWidget* editText(
    QGraphicsItem& over, QRectF where, const QString& text,
    std::function<void(QString)> done, const EditedText& look = {});

//! Whether something is typed there, in the coordinates of the scene
[[nodiscard]] SCORE_LIB_PROCESS_EXPORT bool
isTextEdited(const QGraphicsScene& scene, const QRectF& where);
}
