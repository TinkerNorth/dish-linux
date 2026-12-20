// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/http/SatelliteCatalogRepository.h"

#include "core/catalog/LegacyCatalogTranslator.h"

#include "Network/HTTPClient.h"

#include <utility>

namespace dish::source {

namespace {

// The contract guarantees a 200 catalog carries a non-empty `serverVersion`, so
// an empty one is the tell for a malformed or blank body: getCatalog already ran
// fromJson, and a garbage body yields a default-constructed DTO.
bool isValidFill(const models::CatalogDto& reply) {
    return reply.httpStatus == 200 && reply.reachable && !reply.serverVersion.isEmpty();
}

CatalogError classifyCatalogError(const models::CatalogDto& reply) {
    if (!reply.reachable) { return CatalogError::Unreachable; }
    if (reply.httpStatus != 200) { return CatalogError::ServerError; }
    // reachable + 200 but not a valid fill ⇒ the body didn't parse into a catalog.
    return CatalogError::Malformed;
}

} // namespace

SatelliteCatalogRepository::SatelliteCatalogRepository(Fetch fetch,
                                                       std::chrono::milliseconds freshTtl,
                                                       Clock clock)
    : fetch_(std::move(fetch)), freshTtl_(freshTtl),
      clock_(clock ? std::move(clock) : Clock{std::chrono::steady_clock::now}) {}

SatelliteCatalogRepository::SatelliteCatalogRepository(net::HTTPClient* http,
                                                       std::chrono::milliseconds freshTtl,
                                                       Clock clock)
    : fetch_([http](const QString& ip, int httpPort, const QString& acceptLanguage,
                    const QString& etag, Done done) {
          http->getCatalog(ip, httpPort, acceptLanguage, etag, std::move(done));
      }),
      freshTtl_(freshTtl),
      clock_(clock ? std::move(clock) : Clock{std::chrono::steady_clock::now}) {}

bool SatelliteCatalogRepository::isEntryFreshLocked(
    const CacheEntry& entry, std::chrono::steady_clock::time_point now) const {
    return freshTtl_.count() > 0 && now >= entry.fetchedAt && (now - entry.fetchedAt) < freshTtl_;
}

void SatelliteCatalogRepository::catalogFor(const models::DiscoveredServer& server,
                                            const QString& satelliteId,
                                            const QString& acceptLanguage, CatalogCb cb,
                                            bool forceRefresh) {
    QString conditionalEtag;
    std::optional<models::CatalogDto> cachedCatalog;
    bool freshHit = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = cache_.find(satelliteId);
        if (it != cache_.end()) {
            cachedCatalog = it->second.catalog;
            if (!forceRefresh && isEntryFreshLocked(it->second, clock_())) {
                freshHit = true;
            } else {
                conditionalEtag = it->second.etag;
            }
        }
        if (!freshHit) {
            auto& waiters = inFlight_[satelliteId];
            const bool alreadyInFlight = !waiters.empty();
            waiters.push_back(std::move(cb));
            if (alreadyInFlight) { return; }
        }
    }

    if (freshHit) {
        if (cb) { cb(core::toSuccess(CatalogState{}, *cachedCatalog)); }
        return;
    }

    fetch_(server.ip, server.httpPort, acceptLanguage, conditionalEtag,
           [this, satelliteId, cachedCatalog](const models::CatalogDto& reply) {
               // The pre-fetch baseline. The AsyncState transitions retain this
               // `data` (marked stale) across a revalidate or failure, which is
               // what stops the picker blanking.
               const CatalogState prev = cachedCatalog
                                             ? core::toSuccess(CatalogState{}, *cachedCatalog)
                                             : core::asyncIdle<models::CatalogDto, CatalogError>();
               CatalogState result;
               std::vector<CatalogCb> waiters;

               // A 304 with nothing cached is anomalous — the server claimed our
               // cache is good when we have none — so it reads as ServerError.
               if (reply.notModified) {
                   if (cachedCatalog) {
                       const auto now = clock_();
                       std::lock_guard<std::mutex> lock(mutex_);
                       if (const auto it = cache_.find(satelliteId); it != cache_.end()) {
                           it->second.fetchedAt = now;
                       }
                       const auto fl = inFlight_.find(satelliteId);
                       if (fl != inFlight_.end()) {
                           waiters = std::move(fl->second);
                           inFlight_.erase(fl);
                       }
                       result = core::toRevalidated(prev);
                   } else {
                       std::lock_guard<std::mutex> lock(mutex_);
                       const auto fl = inFlight_.find(satelliteId);
                       if (fl != inFlight_.end()) {
                           waiters = std::move(fl->second);
                           inFlight_.erase(fl);
                       }
                       result = core::toError(prev, CatalogError::ServerError);
                   }
               } else if (!isValidFill(reply)) {
                   // Error still carries the last good copy (stale-on-error), so the
                   // UI shows cached content beside the error chip.
                   std::lock_guard<std::mutex> lock(mutex_);
                   const auto fl = inFlight_.find(satelliteId);
                   if (fl != inFlight_.end()) {
                       waiters = std::move(fl->second);
                       inFlight_.erase(fl);
                   }
                   result = core::toError(prev, classifyCatalogError(reply));
               } else {
                   // Normalize BEFORE caching so one schema reaches the cache and
                   // every caller. The SERVER's ETag still keys revalidation —
                   // normalization is client-local and must not feed back into it.
                   const models::CatalogDto normalized = catalog::normalizeCatalog(reply);
                   const auto now = clock_();
                   {
                       std::lock_guard<std::mutex> lock(mutex_);
                       cache_[satelliteId] = CacheEntry{reply.etag, normalized, now};
                       const auto fl = inFlight_.find(satelliteId);
                       if (fl != inFlight_.end()) {
                           waiters = std::move(fl->second);
                           inFlight_.erase(fl);
                       }
                   }
                   result = core::toSuccess(prev, normalized);
               }

               for (const auto& waiter : waiters) {
                   if (waiter) { waiter(result); }
               }
           });
}

std::optional<models::CatalogDto>
SatelliteCatalogRepository::cached(const QString& satelliteId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = cache_.find(satelliteId);
    if (it == cache_.end()) { return std::nullopt; }
    return it->second.catalog;
}

std::optional<models::CatalogDto>
SatelliteCatalogRepository::tryFresh(const QString& satelliteId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = cache_.find(satelliteId);
    if (it == cache_.end() || !isEntryFreshLocked(it->second, clock_())) { return std::nullopt; }
    return it->second.catalog;
}

} // namespace dish::source
