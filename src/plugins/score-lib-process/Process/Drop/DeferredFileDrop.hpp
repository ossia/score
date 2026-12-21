#pragma once
#include <QMimeData>
#include <QString>

#include <score_lib_process_export.h>

#include <functional>

namespace score
{
struct DocumentContext;
}

namespace Process
{
using FileDropReady = std::function<void(QString)>;
using LocalFileDrop = std::function<void(const QMimeData&)>;

//! The drag owns the returned MIME object.
SCORE_LIB_PROCESS_EXPORT QMimeData* makeDeferredFileDrop(
    QObject& owner, QString suffix, std::function<void(FileDropReady)> acquire);

SCORE_LIB_PROCESS_EXPORT QString deferredFileDropSuffix(const QMimeData&);

//! Only call on a committed, compatible drop.
SCORE_LIB_PROCESS_EXPORT bool commitDeferredFileDrop(
    const QMimeData&, const QObject& target, LocalFileDrop);
SCORE_LIB_PROCESS_EXPORT bool commitDeferredFileDrop(
    const QMimeData&, const QObject& target, const score::DocumentContext&, LocalFileDrop);
}
