#pragma once

// Files dragged from outside score onto a graphics view, as the platform's
// drag and drop delivers them to its viewport: enter, move, then the drop
// when the move was accepted. What takes the drag is what the scene finds
// under the point, as for a user's drag.

#include <QApplication>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QGraphicsView>
#include <QMimeData>
#include <QUrl>

namespace score::test
{

struct FileDrag
{
  //! What the cursor showed over the target: whether the move was accepted
  bool accepted{};
  //! Whether the drop was sent
  bool dropped{};
};

/**
 * @brief Drags \p mime onto \p scenePos of \p view.
 *
 * A refused move ends the drag with a leave, as letting go over a refusing
 * target does; with \p dropAnyway the drop is sent all the same, to check
 * that the target also refuses it then.
 */
inline FileDrag dragMime(
    QGraphicsView& view, QPointF scenePos, QMimeData& mime, bool dropAnyway = false,
    Qt::DropActions actions = Qt::CopyAction)
{
  view.centerOn(scenePos);
  QCoreApplication::processEvents();
  auto* vp = view.viewport();
  const QPointF at = view.mapFromScene(scenePos);

  FileDrag res;
  QDragEnterEvent enter{at.toPoint(), actions, &mime, Qt::LeftButton, Qt::NoModifier};
  QApplication::sendEvent(vp, &enter);
  QDragMoveEvent move{at.toPoint(), actions, &mime, Qt::LeftButton, Qt::NoModifier};
  QApplication::sendEvent(vp, &move);
  res.accepted = move.isAccepted();

  if(res.accepted || dropAnyway)
  {
    QDropEvent drop{at, actions, &mime, Qt::LeftButton, Qt::NoModifier};
    QApplication::sendEvent(vp, &drop);
    res.dropped = true;
  }
  else
  {
    QDragLeaveEvent leave;
    QApplication::sendEvent(vp, &leave);
  }
  return res;
}

//! The data of a drag of \p file from a file manager, as score receives it
//! through Qt's xcb platform plugin, captured from real drags on Linux:
//! Dolphin 26.12 sends these formats and offers Copy, Move and Link,
//! proposing Copy; Thunar sends only text/uri-list, with the same actions.
inline void setDolphinFile(QMimeData& mime, const QString& file)
{
  const QByteArray url = QUrl::fromLocalFile(file).toEncoded();
  mime.setData(QStringLiteral("text/uri-list"), url + "\r\n");
  mime.setData(QStringLiteral("text/plain"), url);
  mime.setData(QStringLiteral("application/x-kde4-urilist"), url + "\r\n");
  mime.setData(
      QStringLiteral("application/vnd.portal.filetransfer"), "S2mrkQME17ajxrbjJzgotA");
  mime.setData(QStringLiteral("application/x-kde-source-id"), ":1.0");
}
constexpr Qt::DropActions fileManagerActions
    = Qt::CopyAction | Qt::MoveAction | Qt::LinkAction;

//! Drags \p file from Dolphin: see setDolphinFile and dragMime.
inline FileDrag dragFromDolphin(
    QGraphicsView& view, QPointF scenePos, const QString& file, bool dropAnyway = false)
{
  QMimeData mime;
  setDolphinFile(mime, file);
  return dragMime(view, scenePos, mime, dropAnyway, fileManagerActions);
}

//! Drags \p files, as a file manager does: see dragMime.
inline FileDrag dragFiles(
    QGraphicsView& view, QPointF scenePos, const QStringList& files,
    bool dropAnyway = false)
{
  QMimeData mime;
  QList<QUrl> urls;
  for(const auto& f : files)
    urls.push_back(QUrl::fromLocalFile(f));
  mime.setUrls(urls);
  return dragMime(view, scenePos, mime, dropAnyway);
}
}
