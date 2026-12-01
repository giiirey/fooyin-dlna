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

#include "dlnaindex.h"

#include <utils/fypaths.h>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Fooyin::Dlna {
namespace {
// A crawl covers the whole library once per server; this only bounds a runaway
// walk over a server with an unusually deep or wide tree.
constexpr int MaxIndexEntries = 20000;

QString indexPath()
{
    return Utils::statePath(u"dlna"_s) + u"/dlna_index.json"_s;
}

QJsonObject entryToJson(const DlnaEntry& entry)
{
    QJsonObject obj;
    obj[u"id"_s] = entry.id;
    obj[u"path"_s] = entry.containerPath;
    obj[u"title"_s] = entry.title;
    obj[u"artist"_s] = entry.artist;
    obj[u"album"_s] = entry.album;
    obj[u"album_artist"_s] = entry.albumArtist;
    obj[u"genre"_s] = entry.genre;
    obj[u"date"_s] = entry.date;
    obj[u"track"_s] = entry.trackNumber;
    obj[u"res"_s] = entry.res;
    obj[u"mime"_s] = entry.mimeType;
    obj[u"size"_s] = entry.size;
    obj[u"duration"_s] = entry.durationMs;
    obj[u"bitrate"_s] = entry.bitrate;
    obj[u"sample_rate"_s] = entry.sampleRate;
    obj[u"channels"_s] = entry.channels;
    obj[u"album_art"_s] = entry.albumArt;
    return obj;
}

DlnaEntry entryFromJson(const QJsonObject& obj)
{
    DlnaEntry entry;
    entry.id = obj.value(u"id"_s).toString();
    entry.containerPath = obj.value(u"path"_s).toString();
    entry.title = obj.value(u"title"_s).toString();
    entry.artist = obj.value(u"artist"_s).toString();
    entry.album = obj.value(u"album"_s).toString();
    entry.albumArtist = obj.value(u"album_artist"_s).toString();
    entry.genre = obj.value(u"genre"_s).toString();
    entry.date = obj.value(u"date"_s).toString();
    entry.trackNumber = obj.value(u"track"_s).toString();
    entry.res = obj.value(u"res"_s).toString();
    entry.mimeType = obj.value(u"mime"_s).toString();
    entry.size = static_cast<qint64>(obj.value(u"size"_s).toDouble(0));
    entry.durationMs = static_cast<qint64>(obj.value(u"duration"_s).toDouble(0));
    entry.bitrate = obj.value(u"bitrate"_s).toInt();
    entry.sampleRate = obj.value(u"sample_rate"_s).toInt();
    entry.channels = obj.value(u"channels"_s).toInt();
    entry.albumArt = obj.value(u"album_art"_s).toString();
    return entry;
}
} // namespace

void DlnaIndex::clear()
{
    m_entries.clear();
    m_entryById.clear();
    m_containerPaths.clear();
    m_crawled.clear();
    m_complete = false;
    m_containerPaths.insert(u"0"_s, u"Root"_s);
}

bool DlnaIndex::isEmpty() const
{
    return m_entries.empty();
}

int DlnaIndex::entryCount() const
{
    return static_cast<int>(m_entries.size());
}

bool DlnaIndex::isComplete() const
{
    return m_complete;
}

void DlnaIndex::markComplete()
{
    m_complete = true;
}

bool DlnaIndex::wasCrawled(const QString& containerId) const
{
    return m_crawled.contains(containerId);
}

void DlnaIndex::markCrawled(const QString& containerId)
{
    m_crawled.insert(containerId);
}

int DlnaIndex::crawledCount() const
{
    return static_cast<int>(m_crawled.size());
}

QString DlnaIndex::pathOf(const QString& parentId, const QString& title) const
{
    const QString parent = m_containerPaths.value(parentId);
    if(title.isEmpty()) {
        return parent;
    }
    if(parent.isEmpty()) {
        return title;
    }
    return parent + u" / " + title;
}

void DlnaIndex::addLevel(const DlnaEntryList& entries)
{
    for(const DlnaEntry& entry : entries) {
        if(entry.id.isEmpty()) {
            continue;
        }
        if(entry.isContainer) {
            if(!m_containerPaths.contains(entry.id)) {
                m_containerPaths.insert(entry.id, pathOf(entry.parentId, entry.title));
            }
            continue;
        }

        const int position = m_entryById.value(entry.id, -1);
        if(position >= 0) {
            DlnaEntry& stored = m_entries.at(static_cast<size_t>(position));
            stored = entry;
            if(stored.containerPath.isEmpty()) {
                stored.containerPath = pathOf(entry.parentId, {});
            }
            continue;
        }
        if(static_cast<int>(m_entries.size()) >= MaxIndexEntries) {
            return;
        }

        DlnaEntry stored = entry;
        stored.containerPath = pathOf(entry.parentId, {});
        m_entryById.insert(entry.id, static_cast<int>(m_entries.size()));
        m_entries.push_back(std::move(stored));
    }
}

int DlnaIndex::bestRank(const DlnaEntry& entry, const QString& query) const
{
    const QStringList fields = { entry.title.toLower(), entry.artist.toLower(), entry.album.toLower(),
                                 entry.albumArtist.toLower(), entry.genre.toLower() };
    for(const QString& field : fields) {
        if(field == query) {
            return Exact;
        }
    }
    for(const QString& field : fields) {
        if(!field.isEmpty() && field.startsWith(query)) {
            return Prefix;
        }
    }
    for(const QString& field : fields) {
        if(field.contains(query)) {
            return Substring;
        }
    }
    return NoMatch;
}

DlnaEntryList DlnaIndex::search(const QString& query, int limit) const
{
    const QString q = query.trimmed().toLower();
    DlnaEntryList result;
    if(q.isEmpty()) {
        return result;
    }

    struct Hit
    {
        int rank;
        int position;
    };
    std::vector<Hit> hits;
    hits.reserve(m_entries.size());
    for(int i = 0; i < static_cast<int>(m_entries.size()); ++i) {
        const int rank = bestRank(m_entries.at(static_cast<size_t>(i)), q);
        if(rank < NoMatch) {
            hits.push_back(Hit{rank, i});
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [this](const Hit& a, const Hit& b) {
        if(a.rank != b.rank) {
            return a.rank < b.rank;
        }
        const DlnaEntry& lhs = m_entries.at(static_cast<size_t>(a.position));
        const DlnaEntry& rhs = m_entries.at(static_cast<size_t>(b.position));
        if(lhs.containerPath != rhs.containerPath) {
            return lhs.containerPath < rhs.containerPath;
        }
        return lhs.trackNumber < rhs.trackNumber;
    });

    for(const Hit& hit : hits) {
        if(static_cast<int>(result.size()) >= limit) {
            break;
        }
        result.push_back(m_entries.at(static_cast<size_t>(hit.position)));
    }
    return result;
}

bool DlnaIndex::load(const QString& serverAddress, const QString& base)
{
    clear();
    if(serverAddress.isEmpty()) {
        return false;
    }

    QFile file{indexPath()};
    if(!file.open(QIODevice::ReadOnly)) {
        return false;
    }

    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    if(error.error != QJsonParseError::NoError || !document.isObject()) {
        return false;
    }

    const QJsonObject record = document.object().value(u"servers"_s).toObject().value(serverAddress).toObject();
    if(record.isEmpty()) {
        return false;
    }

    const QJsonObject containers = record.value(u"containers"_s).toObject();
    for(auto it = containers.constBegin(); it != containers.constEnd(); ++it) {
        m_containerPaths.insert(it.key(), it.value().toString());
    }

    for(const QJsonValue& value : record.value(u"crawled"_s).toArray()) {
        const QString id = value.toString();
        if(!id.isEmpty()) {
            m_crawled.insert(id);
        }
    }
    m_complete = record.value(u"complete"_s).toBool(false);

    // Fall back to the stored base: on the first connect the controller has no
    // base yet, and a persisted entry needs one to build its resource URL.
    const QString storedBase = base.isEmpty() ? record.value(u"base"_s).toString() : base;

    for(const QJsonValue& value : record.value(u"entries"_s).toArray()) {
        const QJsonObject obj = value.toObject();
        DlnaEntry entry = entryFromJson(obj);
        if(entry.id.isEmpty()) {
            continue;
        }
        entry.serverBase = storedBase;
        m_entryById.insert(entry.id, static_cast<int>(m_entries.size()));
        m_entries.push_back(std::move(entry));
    }
    return !m_entries.empty();
}

bool DlnaIndex::save(const QString& serverAddress, const QString& base) const
{
    if(serverAddress.isEmpty()) {
        return false;
    }

    // Keep the other servers' records: the file is shared between them.
    QJsonObject servers;
    QFile file{indexPath()};
    if(file.open(QIODevice::ReadOnly)) {
        QJsonParseError error{};
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
        if(error.error == QJsonParseError::NoError && document.isObject()) {
            servers = document.object().value(u"servers"_s).toObject();
        }
    }

    QJsonObject containers;
    for(auto it = m_containerPaths.constBegin(); it != m_containerPaths.constEnd(); ++it) {
        containers.insert(it.key(), it.value());
    }

    QJsonArray crawled;
    for(const QString& id : m_crawled) {
        crawled.append(id);
    }

    QJsonArray entries;
    for(const DlnaEntry& entry : m_entries) {
        entries.append(entryToJson(entry));
    }

    QJsonObject record;
    record[u"base"_s] = base;
    record[u"complete"_s] = m_complete;
    record[u"containers"_s] = containers;
    record[u"crawled"_s] = crawled;
    record[u"entries"_s] = entries;
    servers.insert(serverAddress, record);

    const QString path = indexPath();
    if(!QDir().mkpath(path.mid(0, path.lastIndexOf(u'/')))) {
        return false;
    }

    QFile out{path};
    if(!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }

    QJsonObject root;
    root[u"servers"_s] = servers;
    out.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    return true;
}
} // namespace Fooyin::Dlna
