#pragma once
#include <score/document/DocumentContext.hpp>
#include <score/model/ObjectEditor.hpp>
#include <score/selection/Selection.hpp>
#include <score/serialization/JSONVisitor.hpp>

#include <QByteArray>
#include <QMimeData>
#include <QPoint>
#include <QString>

#include <catch2/catch_test_macros.hpp>

namespace score::test
{
//! What Ctrl+C puts in the clipboard with `sel` selected
inline void copy(QMimeData& to, const Selection& sel, const score::DocumentContext& ctx)
{
  JSONReader r;
  bool copied = false;
  for(auto& editor : ctx.app.interfaces<score::ObjectEditorList>())
    if((copied = editor.copy(r, sel, ctx)))
      break;
  REQUIRE(copied);
  to.setData(
      QStringLiteral("text/plain"),
      QByteArray{r.buffer.GetString(), int(r.buffer.GetSize())});
}

//! Ctrl+V with nothing focused, away from every view
inline bool paste(const QMimeData& mime, const score::DocumentContext& ctx)
{
  for(auto& editor : ctx.app.interfaces<score::ObjectEditorList>())
    if(editor.paste(QPoint{-100000, -100000}, nullptr, mime, ctx))
      return true;
  return false;
}
}
