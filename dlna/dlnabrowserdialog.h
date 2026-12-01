/*
 * fooyin-dlna
 *
 * Copyright © 2026
 *
 * This file is part of fooyin-dlna, a DLNA/UPnP browser plugin for fooyin.
 *
 * fooyin-dlna is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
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

#include "dlnabrowse.h"
#include "dlnabrowsercontroller.h"
#include "dlnaentry.h"
#include "dlnaindex.h"

#include <gui/trackselectioncontroller.h>
#include <utils/actions/widgetcontext.h>

#include <QAbstractTableModel>
#include <QDialog>
#include <QHash>
#include <QList>
#include <QSet>
#include <QStringList>

class QAction;
class QComboBox;
class QPoint;
class QLineEdit;
class QPushButton;
class QLabel;
class QTreeWidget;
class QTreeWidgetItem;
class QTableView;

namespace Fooyin {
class ActionManager;
class PlaylistHandler;
} // namespace Fooyin

namespace Fooyin::Dlna {
/*!
 * A remembered DLNA server: the user-supplied address ("host:port" or a
 * URL) and, when known, the server's friendly name from its description.
 */
struct DlnaServerRecord
{
    QString address;
    QString name;
};

/*!
 * Table model over a list of DLNA items (playable media).
 */
class DlnaItemsModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    enum Column
    {
        TrackNumber = 0,
        Title,
        Artist,
        Album,
        Year,
        Genre,
        Duration,
        Format,
        Bitrate,
        Size,
        Path,
        ColumnCount
    };

    explicit DlnaItemsModel(QObject* parent = nullptr);

    /*!
     * @p preserveOrder keeps the order the caller passed, which is what search
     * results need: they arrive ranked by relevance. Otherwise the remembered
     * sort column is applied, as for a newly loaded folder.
     */
    void setEntries(const DlnaEntryList& entries, bool preserveOrder = false);
    [[nodiscard]] const DlnaEntryList& entries() const;
    [[nodiscard]] DlnaEntry entryAt(int row) const;

    [[nodiscard]] int rowCount(const QModelIndex& parent = QModelIndex{}) const override;
    [[nodiscard]] int columnCount(const QModelIndex& parent = QModelIndex{}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QVariant headerData(int section, Qt::Orientation orientation,
                                     int role = Qt::DisplayRole) const override;

    /*!
     * Sort the entries by @p column. The table view calls this when a header
     * section is clicked; the column and order are remembered so that newly
     * loaded folders are sorted the same way. Default: track number ascending.
     */
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

private:
    /*!
     * Whether @p a comes before @p b in @p column. Numeric columns (track
     * number, length, bitrate, size) compare as numbers so that "2" sorts
     * before "10"; the rest compare as text.
     */
    [[nodiscard]] bool lessThanColumn(Column column, const DlnaEntry& a, const DlnaEntry& b) const;

    DlnaEntryList m_entries;
    Column m_sortColumn{TrackNumber};
    Qt::SortOrder m_sortOrder{Qt::AscendingOrder};
};

/*!
 * Dialog that lets the user connect to a DLNA media server, browse its
 * container hierarchy, and send playable items to fooyin (play, add to
 * playlist, or queue).
 */
class DlnaRemoteSourceProvider;

class DlnaBrowserDialog : public QDialog
{
    Q_OBJECT

public:
    DlnaBrowserDialog(QNetworkAccessManager* network, TrackSelectionController* trackSelection,
                      ActionManager* actionManager, DlnaRemoteSourceProvider* provider,
                      PlaylistHandler* playlistHandler, QWidget* parent = nullptr);

private:
    void setupUi();
    void onConnect();
    void onConnected(const DlnaDeviceInfo& info);
    void onConnectFailed(const QString& error);
    void onChildrenLoaded(const QString& objectId, const DlnaEntryList& entries, bool ok, const QString& error);
    void onSubtreeLoaded(const QString& objectId, const DlnaEntryList& entries, bool exceeded);
    void addContainerItems(const QString& parentObjectId, const DlnaEntryList& containers);
    QTreeWidgetItem* findTreeItem(const QString& objectId) const;
    void loadContainer(const QString& objectId);
    void showFolderFiles(const QString& objectId, const DlnaEntryList& seed = {});
    void setTableEntries(const DlnaEntryList& items);
    void onSearchClicked();
    void onRebuildClicked();
    void showSearchResults();
    void updateSearchState();
    /*!
     * Walk the container queue for the search index. Browsing only ever sees
     * the levels the user opened, so a full index has to come from this walk;
     * containers already in the index are skipped, and completeness is only
     * claimed when the walk finished without hitting its limits.
     */
    void startIndexCrawl(bool rebuild);
    void fetchNextCrawlLevel();
    void finishCrawl(bool truncated);
    void onCrawlLevelLoaded(const QString& objectId, const DlnaEntryList& entries, bool ok, const QString& error);
    void playSelected();
    void addToPlaylist();
    void createPlaylist();
    void queueSelected();
    void executeAction(TrackAction action, const QString& playlistName = {});
    void executeActionOnEntries(TrackAction action, const DlnaEntryList& entries,
                                const QString& playlistName = {});
    void showTreeContextMenu(const QPoint& pos);
    void runActionOnFolder(const QString& objectId, TrackAction action);
    void runPendingAction(const QString& objectId, const DlnaEntryList& entries);
    void clearPendingAction();
    void updateActionState();
    void loadServers();
    void persistServers();
    void loadState();
    void persistState();
    void refreshServerCombo();
    void onAddServer();
    void onRemoveServer();
    void rememberServer(const QString& address, const QString& name);
    void rememberPath(const QTreeWidgetItem* item);
    void continueRestore();
    [[nodiscard]] QStringList containerPath(const QTreeWidgetItem* item) const;
    [[nodiscard]] int indexOfServer(const QString& address) const;
    [[nodiscard]] bool addCurrentPlaylistEnabled(const DlnaEntryList& entries) const;
    [[nodiscard]] DlnaEntryList selectedEntries() const;
    /*!
     * Name for a new playlist built from @p entries: "albumartist - album" when
     * all tracks belong to one album, "artist" when they share one artist,
     * otherwise "New playlist". Missing metadata does not break the match.
     * A name that a playlist already uses falls back to "New playlist", since
     * fooyin would reuse that playlist and replace its tracks.
     */
    [[nodiscard]] QString playlistNameForEntries(const DlnaEntryList& entries) const;
    [[nodiscard]] QString currentServerAddress() const;
    void setStatus(const QString& text);

    DlnaBrowserController* m_controller;
    TrackSelectionController* m_trackSelection;
    ActionManager* m_actionManager;
    DlnaRemoteSourceProvider* m_provider;
    PlaylistHandler* m_playlistHandler;
    QAction* m_addCurrentAction;
    WidgetContext* m_context;

    QComboBox* m_serverCombo;
    QPushButton* m_connectButton;
    QPushButton* m_addServerButton;
    QPushButton* m_removeServerButton;
    QLabel* m_statusLabel;
    QTreeWidget* m_tree;
    QTableView* m_table;
    DlnaItemsModel* m_itemsModel;
    QPushButton* m_playButton;
    QPushButton* m_addButton;
    QPushButton* m_createPlaylistButton;
    QPushButton* m_queueButton;
    QLabel* m_countLabel;
    QLineEdit* m_searchEdit;
    QPushButton* m_searchButton;
    QPushButton* m_rebuildButton;

    DlnaIndex m_index;
    QStringList m_crawlQueue;
    QSet<QString> m_crawlSeen;
    bool m_crawling{false};
    bool m_searchAfterCrawl{false};
    int m_crawlVisited{0};

    // Bounds for the index walk. Search results are taken from the index rather
    // than streamed, so a fixed result limit is enough.
    static constexpr int MaxCrawlContainers = 1500;
    static constexpr int MaxSearchResults = 200;

    QHash<QString, QTreeWidgetItem*> m_treeItems;
    QSet<QString> m_loadedObjects;
    // Completed subtree walk results per folder; folders that do not fit the
    // controller's walk limits are remembered in m_subtreeExceeded and show
    // nothing silently.
    QHash<QString, DlnaEntryList> m_subtreeCache;
    QSet<QString> m_subtreeExceeded;
    QString m_activeSubtreeWalk;
    QString m_pendingObjectId;
    QList<DlnaServerRecord> m_servers;
    // Last opened folder per server: object ids from the root down to the folder.
    QHash<QString, QStringList> m_paths;
    QString m_lastServer;
    QStringList m_restorePath;
    bool m_restoring{false};
    bool m_connected{false};
    // Context-menu action waiting for a folder whose items are not cached yet:
    // TrackAction::None means nothing is pending.
    TrackAction m_pendingAction{TrackAction::None};
    QString m_pendingActionObjectId;
};
} // namespace Fooyin::Dlna
