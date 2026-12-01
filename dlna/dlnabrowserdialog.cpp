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

#include "dlnabrowserdialog.h"
#include "dlnatrack.h"

#include <core/playlist/playlisthandler.h>
#include <core/track.h>
#include <gui/guiconstants.h>
#include <utils/actions/actionmanager.h>
#include <utils/actions/command.h>
#include <utils/fypaths.h>

#include <QAction>
#include <QAbstractItemView>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSortFilterProxyModel>
#include <QSplitter>
#include <QTableView>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <numeric>
#include <vector>

using namespace Qt::StringLiterals;

namespace Fooyin::Dlna {
namespace {
QString formatDuration(qint64 ms)
{
    if(ms <= 0) {
        return {};
    }
    const int totalSec = static_cast<int>(ms / 1000);
    const int h = totalSec / 3600;
    const int m = (totalSec % 3600) / 60;
    const int s = totalSec % 60;
    if(h > 0) {
        return QString::asprintf("%d:%02d:%02d", h, m, s);
    }
    return QString::asprintf("%d:%02d", m, s);
}

QString formatSize(qint64 bytes)
{
    if(bytes <= 0) {
        return {};
    }
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double v = static_cast<double>(bytes);
    int u = 0;
    while(v >= 1024.0 && u < 4) {
        v /= 1024.0;
        ++u;
    }
    return QString::asprintf("%.1f %s", v, units[u]);
}

QString serversFilePath()
{
    return Utils::statePath(u"dlna"_s) + u"/dlna_servers.json"_s;
}

constexpr int MaxPathDepth = 128;

QString stateFilePath()
{
    return Utils::statePath(u"dlna"_s) + u"/dlna_state.json"_s;
}

QString codecName(const QString& mimeType)
{
    const QString m = mimeType.toLower();
    if(m.contains(u"mpeg"_s) || m == u"audio/mpeg3"_s) return u"MP3"_s;
    if(m.contains(u"flac"_s)) return u"FLAC"_s;
    if(m.contains(u"ogg"_s) && m.contains(u"opus"_s)) return u"Opus"_s;
    if(m.contains(u"opus"_s)) return u"Opus"_s;
    if(m.contains(u"ogg"_s)) return u"Ogg"_s;
    if(m.contains(u"wav"_s)) return u"WAV"_s;
    if(m.contains(u"mp4"_s) || m.contains(u"aac"_s) || m.contains(u"m4a"_s)) return u"M4A"_s;
    return {};
}

QString yearOf(const QString& date)
{
    // DIDL <date> is "YYYY", "YYYY-MM" or "YYYY-MM-DD"; the year is the leading
    // four digits when the value starts with a year.
    if(date.size() >= 4 && date.at(0).isDigit() && date.at(1).isDigit() && date.at(2).isDigit()
       && date.at(3).isDigit()) {
        return date.left(4);
    }
    return {};
}

int trackNumberKey(const QString& raw)
{
    // "12", "012", "12/14" -> 12; empty -> 0, so tracks without a number sort
    // first in ascending order instead of mixing with the numbered ones.
    int n = 0;
    for(int i = 0; i < raw.size(); ++i) {
        const ushort c = raw.at(i).unicode();
        if(c < '0' || c > '9') {
            break;
        }
        n = n * 10 + (c - '0');
    }
    return n;
}
} // namespace

// ---------------------------------------------------------------------------
// DlnaItemsModel
// ---------------------------------------------------------------------------
DlnaItemsModel::DlnaItemsModel(QObject* parent)
    : QAbstractTableModel{parent}
{ }

void DlnaItemsModel::setEntries(const DlnaEntryList& entries, bool preserveOrder)
{
    beginResetModel();
    m_entries = entries;
    // A newly loaded folder keeps the sort the user last chose (by default the
    // track number, ascending). Search results keep their relevance order.
    if(!preserveOrder && m_entries.size() > 1) {
        const bool ascending = m_sortOrder == Qt::AscendingOrder;
        std::stable_sort(m_entries.begin(), m_entries.end(), [this, ascending](const DlnaEntry& a, const DlnaEntry& b) {
            return ascending ? lessThanColumn(m_sortColumn, a, b) : lessThanColumn(m_sortColumn, b, a);
        });
    }
    endResetModel();
}

const DlnaEntryList& DlnaItemsModel::entries() const
{
    return m_entries;
}

DlnaEntry DlnaItemsModel::entryAt(int row) const
{
    if(row >= 0 && row < static_cast<int>(m_entries.size())) {
        return m_entries.at(row);
    }
    return {};
}

int DlnaItemsModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_entries.size());
}

int DlnaItemsModel::columnCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : ColumnCount;
}

QVariant DlnaItemsModel::data(const QModelIndex& index, int role) const
{
    if(!index.isValid() || index.row() >= static_cast<int>(m_entries.size())) {
        return {};
    }
    const DlnaEntry& e = m_entries.at(index.row());

    if(role == Qt::DisplayRole) {
        switch(static_cast<Column>(index.column())) {
        case TrackNumber: return e.trackNumber;
        case Title: return e.title;
        case Artist: return e.artist;
        case Album: return e.album;
        case Year: return yearOf(e.date);
        case Genre: return e.genre;
        case Duration: return formatDuration(e.durationMs);
        case Format: return codecName(e.mimeType);
        case Bitrate: return e.bitrate > 0 ? QString::number(e.bitrate) : QString{};
        case Size: return formatSize(e.size);
        case Path: return e.containerPath;
        default: return {};
        }
    }
    if(role == Qt::ToolTipRole && index.column() == Title) {
        return e.res;
    }
    return {};
}

QVariant DlnaItemsModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if(orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }
    switch(static_cast<Column>(section)) {
    case TrackNumber: return QObject::tr("Track");
    case Title: return QObject::tr("Title");
    case Artist: return QObject::tr("Artist");
    case Album: return QObject::tr("Album");
    case Year: return QObject::tr("Year");
    case Genre: return QObject::tr("Genre");
    case Duration: return QObject::tr("Length");
    case Format: return QObject::tr("Format");
    case Bitrate: return QObject::tr("Bitrate");
    case Size: return QObject::tr("Size");
    case Path: return QObject::tr("Path");
    default: return {};
    }
}

bool DlnaItemsModel::lessThanColumn(Column column, const DlnaEntry& a, const DlnaEntry& b) const
{
    switch(column) {
    case TrackNumber: return trackNumberKey(a.trackNumber) < trackNumberKey(b.trackNumber);
    case Title: return a.title < b.title;
    case Artist: return a.artist < b.artist;
    case Album: return a.album < b.album;
    case Year: return yearOf(a.date) < yearOf(b.date);
    case Genre: return a.genre < b.genre;
    case Duration: return a.durationMs < b.durationMs;
    case Format: return a.mimeType < b.mimeType;
    case Bitrate: return a.bitrate < b.bitrate;
    case Size: return a.size < b.size;
    case Path: return a.containerPath < b.containerPath;
    default: return false;
    }
}

void DlnaItemsModel::sort(int column, Qt::SortOrder order)
{
    if(column < 0 || column >= ColumnCount) {
        return;
    }
    m_sortColumn = static_cast<Column>(column);
    m_sortOrder = order;
    const int n = static_cast<int>(m_entries.size());
    if(n < 2) {
        return;
    }

    std::vector<int> perm(n);
    std::iota(perm.begin(), perm.end(), 0);
    std::stable_sort(perm.begin(), perm.end(), [this, column, order](int a, int b) {
        const DlnaEntry& lhs = m_entries.at(a);
        const DlnaEntry& rhs = m_entries.at(b);
        return order == Qt::AscendingOrder ? lessThanColumn(static_cast<Column>(column), lhs, rhs)
                                          : lessThanColumn(static_cast<Column>(column), rhs, lhs);
    });

    // Remap the persistent indexes so that the selection stays on the same
    // rows' entries instead of being cleared by a model reset.
    const QModelIndexList persistent = persistentIndexList();
    std::vector<int> newRow(n);
    for(int i = 0; i < n; ++i) {
        newRow[perm.at(i)] = i;
    }

    layoutAboutToBeChanged();
    QModelIndexList remapped;
    remapped.reserve(persistent.size());
    for(const QModelIndex& index : persistent) {
        remapped.push_back(createIndex(newRow.at(index.row()), index.column()));
    }
    changePersistentIndexList(persistent, remapped);

    DlnaEntryList sorted;
    sorted.reserve(n);
    for(int i = 0; i < n; ++i) {
        sorted.push_back(m_entries.at(perm.at(i)));
    }
    m_entries = std::move(sorted);
    layoutChanged();
}

// ---------------------------------------------------------------------------
// DlnaBrowserDialog
// ---------------------------------------------------------------------------
DlnaBrowserDialog::DlnaBrowserDialog(QNetworkAccessManager* network, TrackSelectionController* trackSelection,
                                     ActionManager* actionManager, DlnaRemoteSourceProvider* provider,
                                     PlaylistHandler* playlistHandler, QWidget* parent)
    : QDialog{parent}
    , m_controller{new DlnaBrowserController(network, this)}
    , m_trackSelection{trackSelection}
    , m_actionManager{actionManager}
    , m_provider{provider}
    , m_playlistHandler{playlistHandler}
    , m_addCurrentAction{nullptr}
    , m_context{nullptr}
    , m_serverCombo{nullptr}
    , m_connectButton{nullptr}
    , m_addServerButton{nullptr}
    , m_removeServerButton{nullptr}
    , m_statusLabel{nullptr}
    , m_tree{nullptr}
    , m_table{nullptr}
    , m_itemsModel{nullptr}
    , m_playButton{nullptr}
    , m_addButton{nullptr}
    , m_createPlaylistButton{nullptr}
    , m_queueButton{nullptr}
    , m_countLabel{nullptr}
    , m_searchEdit{nullptr}
    , m_searchButton{nullptr}
    , m_rebuildButton{nullptr}
    , m_index{}
{
    setupUi();

    IdList ids;
    ids.push_back(Id{Constants::Context::TrackSelection});
    ids.push_back(Id{u"Fooyin.Context.Dlna"_s});
    m_context = new WidgetContext(this, Context{ids}, this);

    if(m_actionManager) {
        if(auto* cmd = m_actionManager->command(Id{Constants::Actions::AddToCurrent})) {
            m_addCurrentAction = cmd->action();
            // The standard "Add to current playlist" action is kept enabled/disabled
            // by the track selection controller; follow it to keep our button in sync.
            connect(m_addCurrentAction, &QAction::changed, this, &DlnaBrowserDialog::updateActionState);
        }
    }

    connect(m_controller, &DlnaBrowserController::connecting, this,
            [this](const QString& hostPort) { setStatus(tr("Connecting to %1…").arg(hostPort)); });
    connect(m_controller, &DlnaBrowserController::connected, this, &DlnaBrowserDialog::onConnected);
    connect(m_controller, &DlnaBrowserController::connectFailed, this, &DlnaBrowserDialog::onConnectFailed);
    connect(m_controller, &DlnaBrowserController::childrenLoaded, this, &DlnaBrowserDialog::onChildrenLoaded);
    connect(m_controller, &DlnaBrowserController::subtreeLoaded, this, &DlnaBrowserDialog::onSubtreeLoaded);
    connect(m_controller, &DlnaBrowserController::subtreeLevelSeen, this, [this](const QString& containerId,
                                                                                 const DlnaEntryList& entries) {
        m_index.addLevel(entries);
        m_index.markCrawled(containerId);
    });
    connect(m_controller, &DlnaBrowserController::crawlLevelLoaded, this, &DlnaBrowserDialog::onCrawlLevelLoaded);

    loadServers();
    loadState();
    refreshServerCombo();
    if(!m_servers.isEmpty()) {
        // Prefer the server the remembered folder path belongs to, so that the
        // last opened folder can be restored on startup.
        int index = indexOfServer(m_lastServer);
        if(index < 0) {
            index = static_cast<int>(m_servers.size()) - 1;
        }
        m_serverCombo->setCurrentIndex(index);
        onConnect();
    }
}

void DlnaBrowserDialog::setupUi()
{
    setWindowTitle(tr("DLNA Browser"));
    resize(920, 560);

    auto* mainLayout = new QVBoxLayout(this);

    auto* topRow = new QHBoxLayout;
    topRow->addWidget(new QLabel(tr("Server:")));
    m_serverCombo = new QComboBox;
    m_serverCombo->setEditable(true);
    m_serverCombo->setInsertPolicy(QComboBox::NoInsert);
    m_serverCombo->setPlaceholderText(tr("host:port, e.g. 192.168.1.1:8200"));
    m_addServerButton = new QPushButton(tr("Add"));
    m_addServerButton->setToolTip(tr("Remember this server address"));
    m_removeServerButton = new QPushButton(tr("Remove"));
    m_removeServerButton->setToolTip(tr("Forget the selected server"));
    m_connectButton = new QPushButton(tr("Connect"));
    topRow->addWidget(m_serverCombo, 1);
    topRow->addWidget(m_addServerButton);
    topRow->addWidget(m_removeServerButton);
    topRow->addWidget(m_connectButton);
    mainLayout->addLayout(topRow);

    m_statusLabel = new QLabel;
    m_statusLabel->setWordWrap(true);
    mainLayout->addWidget(m_statusLabel);

    m_tree = new QTreeWidget;
    m_tree->setHeaderHidden(true);
    m_tree->setRootIsDecorated(true);
    m_tree->setItemsExpandable(true);
    m_tree->setExpandsOnDoubleClick(true);

    m_itemsModel = new DlnaItemsModel(this);
    m_table = new QTableView;
    m_table->setModel(m_itemsModel);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_table->setSortingEnabled(true);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->verticalHeader()->setVisible(false);
    // Default ordering: track number ascending, so tracks of an album come in
    // play order rather than in whatever order the server returned them.
    m_table->sortByColumn(DlnaItemsModel::TrackNumber, Qt::AscendingOrder);
    m_table->horizontalHeader()->setSortIndicator(DlnaItemsModel::TrackNumber, Qt::AscendingOrder);
    m_table->setColumnWidth(DlnaItemsModel::TrackNumber, 60);

    auto* splitter = new QSplitter(Qt::Horizontal);
    splitter->addWidget(m_tree);
    splitter->addWidget(m_table);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 3);
    mainLayout->addWidget(splitter, 1);

    auto* bottomRow = new QHBoxLayout;
    m_playButton = new QPushButton(tr("Play"));
    m_addButton = new QPushButton(tr("Add to playlist"));
    m_createPlaylistButton = new QPushButton(tr("Create playlist"));
    m_createPlaylistButton->setToolTip(tr("Create a new playlist named after the selected album or artist "
                                         "(\"New playlist\" if a playlist with that name already exists)"));
    m_queueButton = new QPushButton(tr("Queue"));
    m_countLabel = new QLabel;
    m_searchEdit = new QLineEdit;
    m_searchEdit->setPlaceholderText(tr("Search the local index"));
    m_searchEdit->setMinimumWidth(220);
    m_searchEdit->setContextMenuPolicy(Qt::CustomContextMenu);
    m_searchEdit->setToolTip(tr("Right-click to continue indexing where the last crawl stopped"));
    m_searchButton = new QPushButton(tr("Search"));
    m_searchButton->setEnabled(false);
    m_searchButton->setToolTip(tr("Search the locally indexed items"));
    m_rebuildButton = new QPushButton(tr("Rebuild index"));
    m_rebuildButton->setEnabled(false);
    m_rebuildButton->setToolTip(tr("Drop the stored index and walk the server again. Without eventing or a usable "
                                   "SystemUpdateID this is the only way to notice changes."));
    m_playButton->setEnabled(false);
    m_addButton->setEnabled(false);
    m_createPlaylistButton->setEnabled(false);
    m_queueButton->setEnabled(false);
    bottomRow->addWidget(m_playButton);
    bottomRow->addWidget(m_addButton);
    bottomRow->addWidget(m_createPlaylistButton);
    bottomRow->addWidget(m_queueButton);
    bottomRow->addStretch(1);
    bottomRow->addWidget(m_searchEdit);
    bottomRow->addWidget(m_searchButton);
    bottomRow->addWidget(m_rebuildButton);
    bottomRow->addWidget(m_countLabel);
    mainLayout->addLayout(bottomRow);

    connect(m_connectButton, &QPushButton::clicked, this, &DlnaBrowserDialog::onConnect);
    connect(m_addServerButton, &QPushButton::clicked, this, &DlnaBrowserDialog::onAddServer);
    connect(m_removeServerButton, &QPushButton::clicked, this, &DlnaBrowserDialog::onRemoveServer);
    connect(m_playButton, &QPushButton::clicked, this, &DlnaBrowserDialog::playSelected);
    connect(m_addButton, &QPushButton::clicked, this, &DlnaBrowserDialog::addToPlaylist);
    connect(m_createPlaylistButton, &QPushButton::clicked, this, &DlnaBrowserDialog::createPlaylist);
    connect(m_queueButton, &QPushButton::clicked, this, &DlnaBrowserDialog::queueSelected);
    connect(m_searchButton, &QPushButton::clicked, this, &DlnaBrowserDialog::onSearchClicked);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &DlnaBrowserDialog::onSearchClicked);
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString&) { updateSearchState(); });
    connect(m_rebuildButton, &QPushButton::clicked, this, &DlnaBrowserDialog::onRebuildClicked);
    connect(m_searchEdit, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        // Resume is a different thing from a rebuild: it keeps what is already
        // indexed and only walks the folders that were never seen.
        QMenu menu;
        QAction* resume = menu.addAction(tr("Continue indexing"));
        if(menu.exec(m_searchEdit->mapToGlobal(pos)) == resume) {
            m_searchAfterCrawl = !m_searchEdit->text().trimmed().isEmpty();
            startIndexCrawl(false);
        }
    });
    connect(m_table, &QTableView::doubleClicked, this, [this](const QModelIndex&) { playSelected(); });
    connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        const QString objectId = item->data(0, Qt::UserRole).toString();
        if(objectId.isEmpty()) {
            return;
        }
        loadContainer(objectId);
        rememberPath(item);
    });
    connect(m_tree, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem* current, QTreeWidgetItem*) {
                if(!current) {
                    return;
                }
                const QString objectId = current->data(0, Qt::UserRole).toString();
                if(objectId.isEmpty()) {
                    return;
                }
                showFolderFiles(objectId);
                rememberPath(current);
            });
    connect(m_table->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this](const QItemSelection&, const QItemSelection&) { updateActionState(); });

    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tree, &QTreeView::customContextMenuRequested, this,
            &DlnaBrowserDialog::showTreeContextMenu);
}

void DlnaBrowserDialog::onConnect()
{
    const QString hostPort = currentServerAddress();
    if(hostPort.isEmpty()) {
        setStatus(tr("Enter a server address."));
        return;
    }
    m_lastServer = hostPort;
    m_restorePath = m_paths.value(hostPort);
    m_restoring = !m_restorePath.isEmpty();
    m_tree->clear();
    m_treeItems.clear();
    m_itemsModel->setEntries({});
    m_connected = false;
    m_pendingObjectId.clear();
    m_loadedObjects.clear();
    m_subtreeCache.clear();
    m_subtreeExceeded.clear();
    m_activeSubtreeWalk.clear();
    clearPendingAction();
    m_crawlQueue.clear();
    m_crawlSeen.clear();
    m_crawling = false;
    m_searchAfterCrawl = false;
    m_crawlVisited = 0;
    // The index survives a reconnect: it is per server and persisted, so an
    // already complete index needs no network at all for search.
    if(m_index.load(hostPort, m_controller->serverBase()) && !m_searchEdit->text().trimmed().isEmpty()) {
        showSearchResults();
    }
    updateSearchState();
    m_connectButton->setEnabled(false);
    m_controller->connectServer(hostPort);
}

QString DlnaBrowserDialog::currentServerAddress() const
{
    const int index = m_serverCombo->currentIndex();
    const QString text = m_serverCombo->currentText().trimmed();
    if(index >= 0 && index < m_serverCombo->count() && m_serverCombo->itemText(index) == text) {
        // The displayed text matches a list entry; use its stored address
        // (the display text may include the friendly name).
        const QString address = m_serverCombo->itemData(index).toString();
        if(!address.isEmpty()) {
            return address;
        }
    }
    // Otherwise the user typed an address directly.
    return text;
}

void DlnaBrowserDialog::onAddServer()
{
    const QString address = currentServerAddress();
    if(address.isEmpty()) {
        return;
    }
    bool found{false};
    for(const DlnaServerRecord& r : m_servers) {
        if(r.address == address) {
            found = true;
            break;
        }
    }
    if(found) {
        return;
    }
    m_servers.push_back(DlnaServerRecord{address, {}});
    persistServers();
    refreshServerCombo();
}

void DlnaBrowserDialog::onRemoveServer()
{
    const int index = m_serverCombo->currentIndex();
    if(index < 0 || index >= static_cast<int>(m_servers.size())) {
        return;
    }
    // Only remove when an entry is genuinely selected (the displayed text
    // matches the current entry); otherwise the index may be stale from a
    // previously selected item while the user typed a new address.
    if(m_serverCombo->itemText(index) != m_serverCombo->currentText()) {
        return;
    }
    m_servers.removeAt(index);
    persistServers();
    refreshServerCombo();
}

void DlnaBrowserDialog::rememberServer(const QString& address, const QString& name)
{
    if(address.isEmpty()) {
        return;
    }
    // Upsert: update the name if the address is already remembered and
    // move the entry to the end (most recently used last).
    for(int i = 0; i < static_cast<int>(m_servers.size()); ++i) {
        DlnaServerRecord& r = m_servers[i];
        if(r.address == address) {
            r.name = name;
            m_servers.move(i, static_cast<int>(m_servers.size()) - 1);
            persistServers();
            refreshServerCombo();
            return;
        }
    }
    m_servers.push_back(DlnaServerRecord{address, name});
    persistServers();
    refreshServerCombo();
}

void DlnaBrowserDialog::loadServers()
{
    const QString path = serversFilePath();
    QFile file{path};
    if(!file.open(QIODevice::ReadOnly)) {
        return;
    }

    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    if(error.error != QJsonParseError::NoError || !document.isArray()) {
        return;
    }

    for(const QJsonValue& value : document.array()) {
        const QJsonObject obj = value.toObject();
        const QString address = obj.value(u"address"_s).toString().trimmed();
        if(address.isEmpty()) {
            continue;
        }
        bool duplicate{false};
        for(const DlnaServerRecord& r : m_servers) {
            if(r.address == address) {
                duplicate = true;
                break;
            }
        }
        if(!duplicate) {
            m_servers.push_back(DlnaServerRecord{address, obj.value(u"name"_s).toString()});
        }
    }
}

void DlnaBrowserDialog::persistServers()
{
    QJsonArray array;
    for(const DlnaServerRecord& r : m_servers) {
        QJsonObject obj;
        obj[u"address"_s] = r.address;
        obj[u"name"_s] = r.name;
        array.append(obj);
    }

    const QString path = serversFilePath();
    if(!QDir().mkpath(path.mid(0, path.lastIndexOf(u'/')))) {
        return;
    }

    QFile file{path};
    if(!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return;
    }
    file.write(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

QStringList DlnaBrowserDialog::containerPath(const QTreeWidgetItem* item) const
{
    QStringList path;
    for(const QTreeWidgetItem* it = item; it; it = it->parent()) {
        const QString id = it->data(0, Qt::UserRole).toString();
        if(!id.isEmpty()) {
            path.prepend(id);
        }
    }
    if(static_cast<int>(path.size()) > MaxPathDepth) {
        path = path.mid(static_cast<int>(path.size()) - MaxPathDepth);
    }
    return path;
}

void DlnaBrowserDialog::rememberPath(const QTreeWidgetItem* item)
{
    // Skip while restoring, otherwise the restore itself would shorten the
    // remembered path step by step.
    if(m_restoring || !item) {
        return;
    }
    const QString address = currentServerAddress();
    const QString objectId = item->data(0, Qt::UserRole).toString();
    if(address.isEmpty() || objectId.isEmpty()) {
        return;
    }
    const QStringList path = containerPath(item);
    if(m_paths.value(address) == path) {
        return;
    }
    m_paths.insert(address, path);
    m_lastServer = address;
    persistState();
}

void DlnaBrowserDialog::continueRestore()
{
    if(m_restorePath.isEmpty()) {
        m_restoring = false;
        return;
    }
    const QString objectId = m_restorePath.front();
    QTreeWidgetItem* item = findTreeItem(objectId);
    if(!item) {
        // The folder no longer exists on this server (renamed, reindexed, or the
        // path was remembered for another one): keep what has been expanded.
        m_restoring = false;
        m_restorePath.clear();
        return;
    }
    m_restorePath.removeFirst();
    m_tree->expandItem(item);
    loadContainer(objectId);
    if(m_restorePath.isEmpty()) {
        m_restoring = false;
        m_tree->setCurrentItem(item);
    }
}

int DlnaBrowserDialog::indexOfServer(const QString& address) const
{
    for(int i = 0; i < static_cast<int>(m_servers.size()); ++i) {
        if(m_servers.at(i).address == address) {
            return i;
        }
    }
    return -1;
}

void DlnaBrowserDialog::loadState()
{
    const QString path = stateFilePath();
    QFile file{path};
    if(!file.open(QIODevice::ReadOnly)) {
        return;
    }

    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
    if(error.error != QJsonParseError::NoError || !document.isObject()) {
        return;
    }

    const QJsonObject obj = document.object();
    m_lastServer = obj.value(u"last_server"_s).toString().trimmed();
    const QJsonObject paths = obj.value(u"paths"_s).toObject();
    for(auto it = paths.begin(); it != paths.end(); ++it) {
        QStringList folderPath;
        for(const QJsonValue& value : it.value().toArray()) {
            const QString id = value.toString().trimmed();
            if(!id.isEmpty()) {
                folderPath.push_back(id);
            }
        }
        if(!folderPath.isEmpty()) {
            m_paths.insert(it.key(), folderPath);
        }
    }
}

void DlnaBrowserDialog::persistState()
{
    QJsonObject paths;
    for(auto it = m_paths.constBegin(); it != m_paths.constEnd(); ++it) {
        QJsonArray array;
        for(const QString& id : it.value()) {
            array.append(id);
        }
        paths.insert(it.key(), array);
    }

    QJsonObject obj;
    obj[u"last_server"_s] = m_lastServer;
    obj[u"paths"_s] = paths;

    const QString path = stateFilePath();
    if(!QDir().mkpath(path.mid(0, path.lastIndexOf(u'/')))) {
        return;
    }

    QFile file{path};
    if(!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return;
    }
    file.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

void DlnaBrowserDialog::refreshServerCombo()
{
    // Remember which address should stay selected across the rebuild
    // (either a list entry or a typed address).
    const QString desiredAddress = currentServerAddress();

    m_serverCombo->blockSignals(true);
    m_serverCombo->clear();
    for(const DlnaServerRecord& r : m_servers) {
        const QString display = r.name.isEmpty() ? r.address : r.name + u" (" + r.address + u")";
        m_serverCombo->addItem(display, r.address);
    }
    m_serverCombo->blockSignals(false);

    int match{-1};
    for(int i = 0; i < m_serverCombo->count(); ++i) {
        if(m_serverCombo->itemData(i).toString() == desiredAddress) {
            match = i;
            break;
        }
    }
    if(match >= 0) {
        m_serverCombo->setCurrentIndex(match);
    }
    else {
        // No matching entry: keep the typed address (or leave empty).
        m_serverCombo->setCurrentIndex(-1);
        m_serverCombo->setEditText(desiredAddress);
    }

    m_addServerButton->setEnabled(!m_serverCombo->currentText().trimmed().isEmpty());
    m_removeServerButton->setEnabled(m_serverCombo->count() > 0);
}

void DlnaBrowserDialog::onConnected(const DlnaDeviceInfo& info)
{
    m_connected = true;
    m_connectButton->setEnabled(true);
    setStatus(tr("Connected to %1 (%2)").arg(info.friendlyName, info.base));
    rememberServer(currentServerAddress(), info.friendlyName);
    updateSearchState();
    // Go through loadContainer() so the root browse is tracked in
    // m_pendingObjectId and its response is not discarded as "stale".
    loadContainer(u"0"_s);
}

void DlnaBrowserDialog::onConnectFailed(const QString& error)
{
    m_connected = false;
    m_connectButton->setEnabled(true);
    setStatus(tr("Connection failed: %1").arg(error));
}

void DlnaBrowserDialog::onChildrenLoaded(const QString& objectId, const DlnaEntryList& entries, bool ok,
                                         const QString& error)
{
    if(objectId != m_pendingObjectId) {
        // Stale response from a superseded browse request.
        return;
    }
    m_pendingObjectId.clear();

    if(!ok) {
        setStatus(tr("Browse failed: %1").arg(error));
        return;
    }

    // Remember that this container has been browsed so that re-expanding
    // it (or a stale signal) does not add its children a second time.
    m_loadedObjects.insert(objectId);
    // Browsing only ever sees the levels the user opened, so this covers just
    // this folder; a full index still needs the crawl. The level is marked as
    // crawled so the crawl does not fetch it a second time.
    m_index.addLevel(entries);
    m_index.markCrawled(objectId);

    DlnaEntryList containers;
    for(const DlnaEntry& e : entries) {
        if(e.isContainer) {
            containers.push_back(e);
        }
    }
    addContainerItems(objectId, containers);

    if(m_restoring) {
        // Restore walks the remembered path one level per browse response,
        // since tree items only exist once their parent has been browsed.
        // Only the finally selected folder gets a subtree walk, so the levels
        // on the way there are not walked. This response is the folder's own
        // level, so it seeds the walk and the folder is not fetched twice.
        if(m_restorePath.isEmpty()) {
            showFolderFiles(objectId, entries);
        }
        continueRestore();
    }
    else {
        showFolderFiles(objectId, entries);
    }
}

void DlnaBrowserDialog::addContainerItems(const QString& parentObjectId, const DlnaEntryList& containers)
{
    QTreeWidgetItem* parent = (parentObjectId == u"0"_s) ? nullptr : findTreeItem(parentObjectId);
    for(const DlnaEntry& c : containers) {
        auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
        item->setText(0, c.title);
        item->setData(0, Qt::UserRole, c.id);
        m_treeItems.insert(c.id, item);
    }
    // Expand the first level for convenience. During a restore only the
    // remembered chain is expanded, so that no unrelated browse is issued.
    if(parentObjectId == u"0"_s && !m_restoring) {
        m_tree->expandAll();
    }
}

QTreeWidgetItem* DlnaBrowserDialog::findTreeItem(const QString& objectId) const
{
    return m_treeItems.value(objectId, nullptr);
}

void DlnaBrowserDialog::loadContainer(const QString& objectId)
{
    if(!m_connected || objectId.isEmpty() || m_pendingObjectId == objectId
       || m_loadedObjects.contains(objectId)) {
        return;
    }
    m_pendingObjectId = objectId;
    m_controller->browseChildren(objectId);
}

void DlnaBrowserDialog::showFolderFiles(const QString& objectId, const DlnaEntryList& seed)
{
    if(!m_connected || objectId.isEmpty()) {
        return;
    }
    if(m_subtreeCache.contains(objectId)) {
        DlnaEntryList shown;
        if(!m_subtreeExceeded.contains(objectId)) {
            shown = m_subtreeCache.value(objectId);
        }
        setTableEntries(shown);
        return;
    }
    if(m_activeSubtreeWalk == objectId) {
        return; // walk already in flight; its response fills the cache
    }
    if(!m_loadedObjects.contains(objectId)) {
        // Fetch the level once; the response seeds the walk, so this folder
        // is not fetched twice.
        loadContainer(objectId);
        return;
    }
    m_activeSubtreeWalk = objectId;
    m_controller->browseSubtree(objectId, seed);
}

void DlnaBrowserDialog::onSubtreeLoaded(const QString& objectId, const DlnaEntryList& entries, bool exceeded)
{
    if(objectId != m_activeSubtreeWalk) {
        return; // response from a superseded walk
    }
    m_activeSubtreeWalk.clear();
    // A folder over the walk limits shows nothing, without a status message.
    if(exceeded) {
        m_subtreeExceeded.insert(objectId);
        setTableEntries({});
        if(m_pendingAction != TrackAction::None && objectId == m_pendingActionObjectId) {
            clearPendingAction();
            setStatus(tr("The folder is too large to list completely."));
        }
        return;
    }
    m_subtreeCache.insert(objectId, entries);
    setTableEntries(entries);
    runPendingAction(objectId, entries);
}

void DlnaBrowserDialog::setTableEntries(const DlnaEntryList& items)
{
    m_itemsModel->setEntries(items);
    m_countLabel->setText(tr("%1 items").arg(static_cast<int>(items.size())));
    updateActionState();
}

// ---------------------------------------------------------------------------
// Search over the local index.
//
// The index is not a server feature here: this server does not honor
// SimpleQuery, so the only searchable copy of the library is the one built
// from Browse responses. An index built by browsing alone covers just the
// folders the user opened, which is why search triggers a crawl when the index
// is not known to be complete.
// ---------------------------------------------------------------------------
void DlnaBrowserDialog::updateSearchState()
{
    const bool queryGiven = !m_searchEdit->text().trimmed().isEmpty();
    m_searchButton->setEnabled(!m_crawling && m_connected && queryGiven);
    m_rebuildButton->setEnabled(!m_crawling && m_connected);
}

void DlnaBrowserDialog::onRebuildClicked()
{
    if(!m_connected || m_crawling) {
        return;
    }
    // A rebuild is the only way to notice changes: without eventing or a usable
    // SystemUpdateID there is nothing to compare the stored index against.
    m_searchAfterCrawl = !m_searchEdit->text().trimmed().isEmpty();
    startIndexCrawl(true);
}

void DlnaBrowserDialog::onSearchClicked()
{
    const QString query = m_searchEdit->text().trimmed();
    if(query.isEmpty()) {
        setStatus(tr("Enter a search term."));
        return;
    }
    if(!m_connected) {
        setStatus(tr("Connect to a server first."));
        return;
    }
    if(m_crawling) {
        return;
    }
    if(m_index.isEmpty()) {
        // Nothing indexed yet: build the index once, then search it.
        m_searchAfterCrawl = true;
        startIndexCrawl(true);
        return;
    }
    showSearchResults();
}

void DlnaBrowserDialog::showSearchResults()
{
    const QString query = m_searchEdit->text().trimmed();
    const DlnaEntryList results = m_index.search(query, MaxSearchResults);
    m_itemsModel->setEntries(results, true); // relevance order

    if(m_index.isComplete()) {
        m_countLabel->setText(tr("%1 results (%2 items indexed)")
                                  .arg(static_cast<int>(results.size()))
                                  .arg(m_index.entryCount()));
    }
    else {
        // "No results" here does not mean nothing matches: folders that were
        // neither opened nor crawled are simply not in the index.
        m_countLabel->setText(tr("%1 results from a partial index (%2 items, %3 folders crawled)")
                                  .arg(static_cast<int>(results.size()))
                                  .arg(m_index.entryCount())
                                  .arg(m_index.crawledCount()));
    }
    updateActionState();
}

void DlnaBrowserDialog::startIndexCrawl(bool rebuild)
{
    if(!m_connected) {
        return;
    }
    if(rebuild) {
        m_index.clear();
    }
    m_crawlQueue.clear();
    m_crawlSeen.clear();
    m_crawlVisited = 0;
    m_crawling = true;
    m_searchButton->setEnabled(false);
    m_crawlQueue.push_back(u"0"_s);
    setStatus(tr("Indexing…"));
    fetchNextCrawlLevel();
}

void DlnaBrowserDialog::fetchNextCrawlLevel()
{
    while(!m_crawlQueue.isEmpty()) {
        const QString id = m_crawlQueue.front();
        m_crawlQueue.pop_front();
        if(m_crawlSeen.contains(id) || m_index.wasCrawled(id)) {
            // Already in the index from an earlier run. Without eventing or a
            // usable SystemUpdateID this is assumed unchanged; a rebuild is the
            // only way to notice changes.
            continue;
        }
        m_crawlSeen.insert(id);
        if(m_crawlVisited >= MaxCrawlContainers) {
            finishCrawl(true); // completeness cannot be proven
            return;
        }
        ++m_crawlVisited;
        m_controller->crawlLevel(id);
        return; // the response continues the crawl
    }
    m_index.markComplete();
    finishCrawl(false);
}

void DlnaBrowserDialog::onCrawlLevelLoaded(const QString& objectId, const DlnaEntryList& entries, bool ok,
                                           const QString& error)
{
    if(!m_crawling) {
        return;
    }
    if(!ok) {
        // Keep going: a partial index is still usable.
        setStatus(tr("Indexing failed in %1: %2").arg(objectId, error));
        fetchNextCrawlLevel();
        return;
    }

    m_index.addLevel(entries);
    m_index.markCrawled(objectId);
    for(const DlnaEntry& entry : entries) {
        if(entry.isContainer && !m_crawlSeen.contains(entry.id)) {
            m_crawlQueue.push_back(entry.id);
        }
    }

    if(m_crawlVisited % 25 == 0) {
        setStatus(tr("Indexing… %1 items from %2 folders")
                      .arg(m_index.entryCount())
                      .arg(m_crawlVisited));
    }
    fetchNextCrawlLevel();
}

void DlnaBrowserDialog::finishCrawl(bool truncated)
{
    m_crawling = false;

    if(truncated) {
        setStatus(tr("Index limited to %1 folders: %2 items indexed")
                      .arg(MaxCrawlContainers)
                      .arg(m_index.entryCount()));
    }
    else {
        setStatus(tr("Indexed %1 items from %2 folders")
                      .arg(m_index.entryCount())
                      .arg(m_index.crawledCount()));
    }

    if(!m_index.save(currentServerAddress(), m_controller->serverBase())) {
        // The index is still usable for this session, just not for the next start.
        setStatus(tr("Could not save the index"));
    }
    updateSearchState();

    if(m_searchAfterCrawl) {
        m_searchAfterCrawl = false;
        showSearchResults();
    }
}

void DlnaBrowserDialog::playSelected()
{
    if(!selectedEntries().empty()) {
        executeAction(TrackAction::Play);
    }
}

void DlnaBrowserDialog::addToPlaylist()
{
    if(!selectedEntries().empty()) {
        executeAction(TrackAction::AddCurrentPlaylist);
    }
}

void DlnaBrowserDialog::queueSelected()
{
    if(!selectedEntries().empty()) {
        executeAction(TrackAction::AddToQueue);
    }
}

void DlnaBrowserDialog::createPlaylist()
{
    const DlnaEntryList selected = selectedEntries();
    if(!selected.empty()) {
        executeAction(TrackAction::SendNewPlaylist, playlistNameForEntries(selected));
    }
}

void DlnaBrowserDialog::executeAction(TrackAction action, const QString& playlistName)
{
    executeActionOnEntries(action, selectedEntries(), playlistName);
}

void DlnaBrowserDialog::executeActionOnEntries(TrackAction action, const DlnaEntryList& entries,
                                              const QString& playlistName)
{
    if(!m_trackSelection || entries.empty()) {
        return;
    }

    TrackSelection selection;
    for(const DlnaEntry& e : entries) {
        selection.tracks.push_back(trackForEntry(e, m_provider));
    }
    m_trackSelection->changeSelectedTracks(m_context, selection);

    PlaylistAction::ActionOptions options{};
    if(action == TrackAction::Play) {
        options |= PlaylistAction::TempPlaylist;
        options |= PlaylistAction::StartPlayback;
    }
    m_trackSelection->executeAction(action, options, playlistName);
}

// ---------------------------------------------------------------------------
// Tree context menu: the same actions as the bottom buttons, but applied to
// every item of the folder instead of to the table selection. The table shows a
// folder's whole subtree, so "all" means that same set of items.
// ---------------------------------------------------------------------------
void DlnaBrowserDialog::showTreeContextMenu(const QPoint& pos)
{
    if(!m_connected) {
        return;
    }
    // pos is in the tree's viewport coordinates.
    QTreeWidgetItem* item = m_tree->itemAt(pos);
    if(!item) {
        return;
    }
    const QString objectId = item->data(0, Qt::UserRole).toString();
    if(objectId.isEmpty()) {
        return;
    }
    m_tree->setCurrentItem(item);

    const bool cached = m_subtreeCache.contains(objectId);
    const DlnaEntryList known = cached ? m_subtreeCache.value(objectId) : DlnaEntryList{};
    const bool tooLarge = m_subtreeExceeded.contains(objectId);
    // A folder that has not been browsed yet is fetched on demand when an entry
    // is used, so its entries are enabled even when nothing is cached.
    const bool canRun = !tooLarge && (!cached || !known.empty());

    QMenu menu(tr("Folder"), m_tree);
    auto addEntry = [this, &menu, objectId, canRun](TrackAction action, const QString& label, bool enabled) {
        QAction* entry = menu.addAction(label);
        entry->setEnabled(enabled);
        connect(entry, &QAction::triggered, this, [this, action, objectId] {
            runActionOnFolder(objectId, action);
        });
    };

    addEntry(TrackAction::Play, tr("Play all"), canRun);
    addEntry(TrackAction::AddCurrentPlaylist, tr("Add all to playlist"),
             canRun && (known.empty() || addCurrentPlaylistEnabled(known)));
    addEntry(TrackAction::SendNewPlaylist, tr("Create playlist"), canRun);
    addEntry(TrackAction::AddToQueue, tr("Queue all"), canRun);

    // pos is in the tree's viewport coordinates, so itemAt takes it as is and
    // the menu is popped up at the equivalent global position.
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

void DlnaBrowserDialog::runActionOnFolder(const QString& objectId, TrackAction action)
{
    if(!m_connected || objectId.isEmpty()) {
        return;
    }
    if(m_subtreeCache.contains(objectId)) {
        const DlnaEntryList entries = m_subtreeCache.value(objectId);
        if(entries.empty()) {
            setStatus(tr("The folder has no playable items."));
            return;
        }
        const QString name = action == TrackAction::SendNewPlaylist ? playlistNameForEntries(entries) : QString{};
        executeActionOnEntries(action, entries, name);
        return;
    }
    // The folder's items are not known yet: remember the action and run it when
    // the walk answers, since showFolderFiles may need a browse before that.
    m_pendingAction = action;
    m_pendingActionObjectId = objectId;
    showFolderFiles(objectId);
}

void DlnaBrowserDialog::runPendingAction(const QString& objectId, const DlnaEntryList& entries)
{
    if(m_pendingAction == TrackAction::None || objectId != m_pendingActionObjectId) {
        return;
    }
    const TrackAction action = m_pendingAction;
    clearPendingAction();
    if(entries.empty()) {
        setStatus(tr("The folder has no playable items."));
        return;
    }
    const QString name = action == TrackAction::SendNewPlaylist ? playlistNameForEntries(entries) : QString{};
    executeActionOnEntries(action, entries, name);
}

void DlnaBrowserDialog::clearPendingAction()
{
    m_pendingAction = TrackAction::None;
    m_pendingActionObjectId.clear();
}

bool DlnaBrowserDialog::addCurrentPlaylistEnabled(const DlnaEntryList& entries) const
{
    if(!m_trackSelection || !m_addCurrentAction) {
        return true;
    }

    TrackSelection selection;
    for(const DlnaEntry& e : entries) {
        selection.tracks.push_back(trackForEntry(e, m_provider));
    }

    // Unknown actions are treated as enabled so the button is not
    // inadvertently disabled if the standard action is missing.
    return m_trackSelection->selectionActionEnabled(m_addCurrentAction, selection).value_or(true);
}

void DlnaBrowserDialog::updateActionState()
{
    const DlnaEntryList selected = selectedEntries();
    const int count = static_cast<int>(selected.size());
    const bool hasAny = !m_itemsModel->entries().empty();
    const bool hasSel = count > 0;
    m_playButton->setEnabled(m_connected && hasAny);
    m_addButton->setEnabled(m_connected && hasSel && addCurrentPlaylistEnabled(selected));
    m_queueButton->setEnabled(m_connected && hasSel);
    m_createPlaylistButton->setEnabled(m_connected && hasSel);
    if(hasSel) {
        m_countLabel->setText(tr("%1 of %2 selected").arg(count).arg(static_cast<int>(m_itemsModel->entries().size())));
    }
    else {
        m_countLabel->setText(tr("%1 items").arg(static_cast<int>(m_itemsModel->entries().size())));
    }
}

DlnaEntryList DlnaBrowserDialog::selectedEntries() const
{
    DlnaEntryList result;
    if(!m_table) {
        return result;
    }
    const auto* selection = m_table->selectionModel();
    if(!selection) {
        return result;
    }
    const QModelIndexList indexes = selection->selectedRows();
    const auto* proxy = qobject_cast<const QSortFilterProxyModel*>(selection->model());
    for(const QModelIndex& index : indexes) {
        const QModelIndex source = proxy ? proxy->mapToSource(index) : index;
        result.push_back(m_itemsModel->entryAt(source.row()));
    }
    return result;
}

QString DlnaBrowserDialog::playlistNameForEntries(const DlnaEntryList& entries) const
{
    const QString newPlaylistName = tr("New playlist");
    QString album;
    QString albumArtist;
    QString artist;
    bool sameAlbum = true;
    bool sameArtist = true;

    for(const DlnaEntry& e : entries) {
        const QString entryArtist = e.artist.trimmed();
        const QString entryAlbumArtist = (e.albumArtist.isEmpty() ? e.artist : e.albumArtist).trimmed();
        const QString entryAlbum = e.album.trimmed();

        if(!entryAlbum.isEmpty() && !entryAlbumArtist.isEmpty()) {
            if(album.isEmpty()) {
                album = entryAlbum;
                albumArtist = entryAlbumArtist;
            }
            else if(entryAlbum != album || entryAlbumArtist != albumArtist) {
                sameAlbum = false;
            }
        }
        if(!entryArtist.isEmpty()) {
            if(artist.isEmpty()) {
                artist = entryArtist;
            }
            else if(entryArtist != artist) {
                sameArtist = false;
            }
        }
    }

    QString name;
    if(sameAlbum && !album.isEmpty()) {
        name = albumArtist + u" - "_s + album;
    }
    else if(sameArtist && !artist.isEmpty()) {
        name = artist;
    }
    else {
        name = newPlaylistName;
    }

    // A name already used by a playlist would be reused by fooyin and its
    // tracks replaced, so fall back to the generic name in that case.
    if(m_playlistHandler && m_playlistHandler->playlistByName(name)) {
        return newPlaylistName;
    }
    return name;
}

void DlnaBrowserDialog::setStatus(const QString& text)
{
    m_statusLabel->setText(text);
}
} // namespace Fooyin::Dlna
