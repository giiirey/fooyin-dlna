/*
 * fooyin-dlna
 *
 * Copyright © 2026
 *
 * This file is part of fooyin-dlna, a DLNA/UPnP browser plugin for fooyin.
 *
 * fooyin-dlna is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3.0, or (at your option)
 * any later version.
 *
 * fooyin-dlna is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with fooyin-dlna.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#pragma once

#include "dlnaentry.h"

#include <QHash>
#include <QSet>
#include <QString>

#include <vector>

namespace Fooyin::Dlna {
/*!
 * Local index of browsed DLNA items, used for search.
 *
 * Servers that do not implement the ContentDirectory Search action, or that
 * implement it without honoring SimpleQuery (MiniDLNA), can only be searched
 * through a local index. The index needs no extra requests: every Browse
 * response already carries the metadata, so an index is what a browse
 * returned, kept instead of discarded.
 *
 * A full index comes from a crawl over the container queue, not from browsing:
 * browsing only ever sees the levels the user opened. Levels that are seen are
 * remembered so a later crawl does not fetch them again; whether the whole
 * library was covered is tracked separately, since search results from a
 * partial index must be reported as such.
 */
class DlnaIndex
{
public:
    //! Relevance rank, from best to worst.
    enum Rank
    {
        Exact = 0,
        Prefix,
        Substring,
        NoMatch
    };

    DlnaIndex() { clear(); }

    void clear();

    [[nodiscard]] bool isEmpty() const;
    [[nodiscard]] int entryCount() const;

    /*!
     * Add the items of one browsed level. Container paths are remembered from
     * the parent chain, so each item keeps the folder it was found in. Items
     * already indexed under the same object id are updated, not added twice.
     */
    void addLevel(const DlnaEntryList& entries);

    /*!
     * Matches for @p query, best rank first, up to @p limit. Matching is
     * case-insensitive over title, artist, album, album artist and genre.
     */
    [[nodiscard]] DlnaEntryList search(const QString& query, int limit) const;

    /*!
     * Completeness is only proven when a crawl finished without hitting its
     * limits; otherwise the index covers just the levels that were seen.
     */
    [[nodiscard]] bool isComplete() const;
    void markComplete();

    [[nodiscard]] bool wasCrawled(const QString& containerId) const;
    void markCrawled(const QString& containerId);
    [[nodiscard]] int crawledCount() const;

    /*!
     * The stored @p base is applied to the loaded entries: a persisted record
     * has no server base on its own, and playback needs one to build the
     * resource URL.
     */
    [[nodiscard]] bool load(const QString& serverAddress, const QString& base);
    bool save(const QString& serverAddress, const QString& base) const;

private:
    std::vector<DlnaEntry> m_entries;
    QHash<QString, int> m_entryById;          // object id -> position, so an id is stored once
    QHash<QString, QString> m_containerPaths;  // container id -> display path
    QSet<QString> m_crawled;                   // containers whose level is in the index
    bool m_complete{false};

    [[nodiscard]] int bestRank(const DlnaEntry& entry, const QString& query) const;
    [[nodiscard]] QString pathOf(const QString& parentId, const QString& title) const;
};
} // namespace Fooyin::Dlna
