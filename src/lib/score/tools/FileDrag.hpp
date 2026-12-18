#pragma once
#include <QString>
#include <QStringList>

#include <score_lib_base_export.h>

class QMimeData;
class QObject;

namespace score
{
//! Whether a drag carries files and none of score's own data: a cable, a
//! process, a preset, device nodes...
SCORE_LIB_BASE_EXPORT bool isPlainFileDrag(const QMimeData& mime);

//! The local file a plain file drag carries when it carries exactly one.
SCORE_LIB_BASE_EXPORT QString singleDroppedFile(const QMimeData& mime);

//! Whether `path` has one of `suffixes`, given in lower case; any suffix when
//! there are none.
SCORE_LIB_BASE_EXPORT bool
fileSuffixAccepted(const QStringList& suffixes, const QString& path);

//! Whether the widget of a file control refuses `mime`: a plain file drag
//! that is not one file with an extension of its "acceptedFileSuffixes"
//! property (Process::setAcceptedFiles). A widget without the property, and a
//! drag of score's own data, are not refused here.
SCORE_LIB_BASE_EXPORT bool refusesFileDrag(const QObject& item, const QMimeData& mime);
}
