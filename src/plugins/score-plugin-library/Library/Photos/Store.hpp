#pragma once
#include <Library/MediaCredit.hpp>
#include <Library/Photos/Catalog.hpp>

#include <stop_token>

namespace Library::Photos
{
//! Worker only. The caller tracks the explicit Unsplash selection before downloading.
QString publish(Provider, const Item&, const QByteArray& payload, const QString& userLibrary,
                QString& error, std::stop_token stop = {}, bool sessionOfflineAuthorized = false);
MediaCredit credit(Provider, const QString& file, const QString& userLibrary, std::stop_token = {});
}
