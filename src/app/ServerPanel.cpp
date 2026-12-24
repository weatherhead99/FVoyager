#include "ServerPanel.h"

#include "ServerConnection.h"

#include "fv/core/remote/RemoteClient.h"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFont>
#include <QPointer>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>

namespace fv::app {

namespace {

const QString kHostsKey = QStringLiteral("servers/recentHosts");
constexpr int kConnectionRole = Qt::UserRole;      // top-level items: ServerConnection*
constexpr int kTargetRole = Qt::UserRole + 1;      // children: target name
constexpr int kJobRole = Qt::UserRole + 2;         // top-level items still connecting: ServerJob*
constexpr int kKindRole = Qt::UserRole + 3;        // file browser items: Kind
constexpr int kPathRole = Qt::UserRole + 4;        // directories and files: path on the server
constexpr int kLoadedRole = Qt::UserRole + 5;      // directories, files: listed (or being listed)
constexpr int kHduRole = Qt::UserRole + 6;         // a file's entries: index
constexpr int kOpeningRole = Qt::UserRole + 7;     // files, entries: being opened

enum Kind { Files = 1, Directory, File, Hdu };

QString humanSize(std::uint64_t bytes) {
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double v = static_cast<double>(bytes);
    int u = 0;
    while (v >= 1000.0 && u < 4) {
        v /= 1000.0;
        ++u;
    }
    return u == 0 ? QStringLiteral("%1 B").arg(bytes) : QStringLiteral("%1 %2").arg(v, 0, 'f', v < 10 ? 1 : 0).arg(units[u]);
}

/// A server path's child: the server resolves it (either separator works on Windows).
QString childPath(const QString& dir, const QString& name) {
    return dir.endsWith(QLatin1Char('/')) || dir.endsWith(QLatin1Char('\\')) ? dir + name : dir + QLatin1Char('/') + name;
}

QTreeWidgetItem* makeDirectoryItem(QTreeWidgetItem* parent, const QString& name, const QString& path) {
    auto* item = new QTreeWidgetItem(parent, {name});
    item->setData(0, kKindRole, Directory);
    item->setData(0, kPathRole, path);
    item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
    item->setToolTip(0, path);
    return item;
}

} // namespace

// --- ConnectDialog ---------------------------------------------------------------

ConnectDialog::ConnectDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Connect to Server"));
    host_ = new QComboBox(this);
    host_->setEditable(true);
    host_->setInsertPolicy(QComboBox::NoInsert);
    host_->addItems(QSettings().value(kHostsKey).toStringList());
    host_->setCurrentText(host_->count() > 0 ? host_->itemText(0) : QString());
    host_->lineEdit()->setPlaceholderText(tr("this computer"));
    host_->setToolTip(tr("An SSH destination, as for ssh: a Host from ~/.ssh/config or user@host. "
                         "Login must work without a password prompt (keys or an agent). "
                         "Empty: servers on this computer."));
    auto* find = find_ = new QPushButton(tr("&Find Servers"), this);
    list_ = new QListWidget(this);
    status_ = new QLabel(this);
    status_->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    ok_ = buttons->button(QDialogButtonBox::Ok);
    ok_->setText(tr("&Connect"));
    ok_->setEnabled(false);

    auto* hostRow = new QHBoxLayout;
    hostRow->addWidget(host_, 1);
    hostRow->addWidget(find);
    auto* hostLabel = new QLabel(tr("&Host:"), this);
    hostLabel->setBuddy(host_);
    auto* form = new QFormLayout;
    form->addRow(hostLabel, hostRow);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form);
    layout->addWidget(new QLabel(tr("Servers and viewers running there:"), this));
    layout->addWidget(list_, 1);
    layout->addWidget(status_);
    layout->addWidget(buttons);
    resize(520, 360);

    connect(find, &QPushButton::clicked, this, &ConnectDialog::findServers);
    connect(host_->lineEdit(), &QLineEdit::returnPressed, this, &ConnectDialog::findServers);
    connect(host_, &QComboBox::currentTextChanged, this, [this] {
        delete job_;   // a listing of the previous host
        find_->setEnabled(true);
        status_->clear();
        list_->clear();
        found_.clear();
        ok_->setEnabled(false);
    });
    connect(list_, &QListWidget::currentRowChanged, this, [this](int row) { ok_->setEnabled(row >= 0); });
    connect(list_, &QListWidget::itemDoubleClicked, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(this, &QDialog::accepted, this, [this] {
        const int row = list_->currentRow();
        if (row >= 0 && static_cast<std::size_t>(row) < found_.size()) chosen_ = found_[static_cast<std::size_t>(row)];
        // Remember the host, most recent first.
        QStringList hosts = QSettings().value(kHostsKey).toStringList();
        hosts.removeAll(foundHost_);
        if (!foundHost_.isEmpty()) hosts.prepend(foundHost_);
        while (hosts.size() > 10) hosts.removeLast();
        QSettings().setValue(kHostsKey, hosts);
    });
}

QString ConnectDialog::host() const { return foundHost_; }

void ConnectDialog::findServers() {
    const QString host = host_->currentText().trimmed();
    list_->clear();
    found_.clear();
    ok_->setEnabled(false);
    status_->setText(host.isEmpty() ? tr("Looking on this computer…") : tr("Asking %1 over SSH…").arg(host));
    delete job_;
    find_->setEnabled(false);
    // Deleted with the dialog (Cancel) or by a new search.
    job_ = ServerConnection::list(host, this, [this, host](auto servers, const QString& error) {
        find_->setEnabled(true);
        if (!servers) {
            status_->setText(error);
            return;
        }
        showServers(host, std::move(*servers));
    });
}

void ConnectDialog::showServers(const QString& host, std::vector<remote::ConnectionInfo> servers) {
    foundHost_ = host;
    found_ = std::move(servers);
    for (const remote::ConnectionInfo& s : found_) {
        const QString started =
            QDateTime::fromSecsSinceEpoch(static_cast<qint64>(s.started)).toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        list_->addItem(tr("%1 — %2, started %3 (pid %4)")
                           .arg(QString::fromStdString(s.name), QString::fromStdString(s.server), started)
                           .arg(s.pid));
    }
    status_->setText(found_.empty() ? tr("No servers or viewers are running there.")
                                    : tr("Pick one and Connect."));
    if (!found_.empty()) list_->setCurrentRow(0);
}

// --- ServerPanel ------------------------------------------------------------------

ServerPanel::ServerPanel(QWidget* parent) : QWidget(parent) {
    tree_ = new QTreeWidget(this);
    tree_->setHeaderLabels({tr("Server / target"), tr("Layers")});
    tree_->headerItem()->setToolTip(1, tr("Layers of a target, size of a file"));
    tree_->setTextElideMode(Qt::ElideMiddle);   // long root paths keep both ends
    tree_->header()->setStretchLastSection(false);
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    tree_->setToolTip(tr("Servers whose data is pulled as you view it; double-click a target to show it"));
    auto* connectButton = new QPushButton(tr("Connect…"), this);
    refresh_ = new QPushButton(tr("Refresh"), this);
    disconnect_ = new QPushButton(tr("Disconnect"), this);
    refresh_->setEnabled(false);
    disconnect_->setEnabled(false);

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(connectButton);
    buttons->addWidget(refresh_);
    buttons->addWidget(disconnect_);
    buttons->addStretch(1);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->addLayout(buttons);
    layout->addWidget(tree_, 1);

    connect(connectButton, &QPushButton::clicked, this, &ServerPanel::connectToServer);
    connect(refresh_, &QPushButton::clicked, this, [this] {
        if (ServerConnection* c = connectionOf(tree_->currentItem())) refresh(c);
    });
    connect(disconnect_, &QPushButton::clicked, this, &ServerPanel::disconnectSelected);
    connect(tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        refresh_->setEnabled(item != nullptr);
        disconnect_->setEnabled(item != nullptr);
    });
    connect(tree_, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        const int kind = item->data(0, kKindRole).toInt();
        if (kind == File || kind == Hdu) {
            openFile(item);
            return;
        }
        const QString target = item->data(0, kTargetRole).toString();
        if (ServerConnection* c = connectionOf(item); c && !target.isEmpty()) emit targetActivated(c, target);
    });
    connect(tree_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        if (item->data(0, kLoadedRole).toBool()) return;
        if (item->data(0, kKindRole).toInt() == Directory) loadDirectory(item);
        else if (item->data(0, kKindRole).toInt() == File) loadHdus(item);
    });
}

ServerPanel::~ServerPanel() = default;

void ServerPanel::connectToServer() {
    ConnectDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted || dialog.server().commandPort == 0) return;
    const QString host = dialog.host();
    const remote::ConnectionInfo info = dialog.server();
    const QString label =
        (host.isEmpty() ? QStringLiteral("local") : host) + QLatin1Char(':') + QString::fromStdString(info.name);
    auto* pending = new QTreeWidgetItem(tree_, {tr("%1 (connecting…)").arg(label)});
    pending->setForeground(0, palette().brush(QPalette::Disabled, QPalette::Text));
    pending->setToolTip(0, host.isEmpty() ? tr("Waiting for it to answer; Disconnect cancels")
                                          : tr("Opening an SSH tunnel to %1; Disconnect cancels").arg(host));
    tree_->setCurrentItem(pending);
    ServerJob* job = ServerConnection::open(host, info, this, [this, pending, label](auto c, const QString& error) {
        delete pending;
        if (!c) {
            QMessageBox::warning(this, tr("Connect to %1").arg(label), error);
            return;
        }
        addConnection(std::move(c));
    });
    pending->setData(0, kJobRole, QVariant::fromValue(static_cast<void*>(job)));
}

void ServerPanel::addConnection(std::unique_ptr<ServerConnection> c) {
    ServerConnection* raw = c.get();
    connections_.push_back(std::move(c));
    auto* item = new QTreeWidgetItem(tree_, {raw->label()});
    item->setData(0, kConnectionRole, QVariant::fromValue(static_cast<void*>(raw)));
    const auto describe = [raw] {
        return tr("%1, pid %2%3")
            .arg(QString::fromStdString(raw->info().server))
            .arg(raw->info().pid)
            .arg(raw->host().isEmpty() ? QString()
                                       : tr("\nThrough an SSH tunnel: local ports %1 (commands), %2 (events)")
                                             .arg(raw->localInfo().commandPort)
                                             .arg(raw->localInfo().eventPort));
    };
    item->setToolTip(0, describe());
    item->setExpanded(true);
    tree_->setCurrentItem(item);
    connect(raw, &ServerConnection::targetEvent, this, [this, raw](const QString& target, remote::TargetEvent e) {
        // Added, removed, displayed: the list changes (not for new pixels or settings).
        if (e != remote::TargetEvent::Updated && e != remote::TargetEvent::Settings) refresh(raw);
        emit serverTargetChanged(raw, target, e);
    });
    connect(raw, &ServerConnection::healthChanged, this, [this, raw](const QString& problem) {
        QTreeWidgetItem* it = itemOf(raw);
        if (!it || it->foreground(0).color() == Qt::red || raw->isReconnecting()) return;   // lost, or being reopened
        it->setText(0, problem.isEmpty() ? raw->label() : tr("%1 (not answering)").arg(raw->label()));
        it->setForeground(0, problem.isEmpty() ? QBrush() : QBrush(QColor(0xcc, 0x66, 0x00)));
        if (!problem.isEmpty()) it->setToolTip(0, problem);
    });
    connect(raw, &ServerConnection::reconnectScheduled, this, [this, raw](const QString& why, int seconds) {
        if (QTreeWidgetItem* it = itemOf(raw)) {
            it->setText(0, tr("%1 (reconnecting…)").arg(raw->label()));
            it->setForeground(0, QBrush(QColor(0xcc, 0x66, 0x00)));
            it->setToolTip(0, tr("The SSH tunnel dropped: %1\nTrying again in %n s; Disconnect stops trying.", nullptr,
                                 seconds)
                                  .arg(why));
        }
    });
    connect(raw, &ServerConnection::reconnected, this, [this, raw, describe](bool restarted) {
        if (QTreeWidgetItem* it = itemOf(raw)) {
            it->setText(0, raw->label());
            it->setForeground(0, QBrush());
            it->setToolTip(0, describe() + (restarted ? tr("\nReconnected to the server, which had restarted")
                                                      : tr("\nReconnected")));
        }
        refresh(raw);   // targets added or removed meanwhile
        emit serverReconnected(raw, restarted);
    });
    connect(raw, &ServerConnection::lost, this, [this, raw](const QString& why) {
        if (QTreeWidgetItem* it = itemOf(raw)) {
            it->setText(0, tr("%1 (disconnected)").arg(raw->label()));
            it->setForeground(0, QBrush(Qt::red));
            it->setToolTip(0, why);
        }
    });
    refresh(raw);
    // A server with roots (fvoyager-server) gets a file browser; others
    // answer Unsupported and get none.
    raw->inBackground(this, std::chrono::seconds(15),
                      [this, c = QPointer<ServerConnection>(raw)](remote::RemoteClient& client) -> std::function<void()> {
                          try {
                              return [this, c, roots = client.listFiles("")] {
                                  if (c) addFiles(c, roots);
                              };
                          } catch (const std::exception&) {
                              return {};
                          }
                      });
}

QTreeWidgetItem* ServerPanel::filesItem(ServerConnection* connection) const {
    QTreeWidgetItem* top = itemOf(connection);
    for (int i = 0; top && i < top->childCount(); ++i)
        if (top->child(i)->data(0, kKindRole).toInt() == Files) return top->child(i);
    return nullptr;
}

void ServerPanel::addFiles(ServerConnection* connection, const remote::FileListing& roots) {
    QTreeWidgetItem* top = itemOf(connection);
    if (!top || filesItem(connection)) return;
    auto* files = new QTreeWidgetItem(top, {tr("Files")});
    files->setData(0, kKindRole, Files);
    files->setToolTip(0, tr("Files under the server's roots (--root); double-click one to open it there"));
    QFont italic = files->font(0);
    italic.setItalic(true);
    files->setFont(0, italic);
    for (const remote::FileEntry& r : roots.entries)
        makeDirectoryItem(files, QString::fromStdString(r.name), QString::fromStdString(r.name));
    files->setExpanded(true);
}

void ServerPanel::loadDirectory(QTreeWidgetItem* item) {
    ServerConnection* c = connectionOf(item);
    if (!c) return;
    item->setData(0, kLoadedRole, true);
    qDeleteAll(item->takeChildren());
    auto* loading = new QTreeWidgetItem(item, {tr("Listing…")});
    loading->setDisabled(true);
    const QString path = item->data(0, kPathRole).toString();
    c->inBackground(this, std::chrono::seconds(15),
                    [this, c = QPointer<ServerConnection>(c), path](remote::RemoteClient& client) -> std::function<void()> {
                        remote::FileListing listing;
                        QString error;
                        try {
                            listing = client.listFiles(path.toStdString());
                        } catch (const std::exception& e) {
                            error = QString::fromStdString(e.what());
                        }
                        return [this, c, path, listing = std::move(listing), error] {
                            if (c) fillDirectory(c, path, listing, error);
                        };
                    });
}

void ServerPanel::fillDirectory(ServerConnection* connection, const QString& path, const remote::FileListing& listing,
                                const QString& error) {
    // The item may have gone (refresh, collapse and re-list): find it again.
    QTreeWidgetItem* item = nullptr;
    std::vector<QTreeWidgetItem*> stack;
    if (QTreeWidgetItem* files = filesItem(connection)) stack.push_back(files);
    while (!stack.empty() && !item) {
        QTreeWidgetItem* it = stack.back();
        stack.pop_back();
        if (it->data(0, kKindRole).toInt() == Directory && it->data(0, kPathRole).toString() == path) item = it;
        for (int i = 0; i < it->childCount(); ++i) stack.push_back(it->child(i));
    }
    if (!item) return;
    qDeleteAll(item->takeChildren());
    if (!error.isEmpty()) {
        auto* e = new QTreeWidgetItem(item, {tr("(%1)").arg(error)});
        e->setDisabled(true);
        item->setData(0, kLoadedRole, false);   // try again on the next expand
        return;
    }
    for (const remote::FileEntry& f : listing.entries) {
        const QString name = QString::fromStdString(f.name);
        const QString full = childPath(path, name);
        if (f.directory) {
            makeDirectoryItem(item, name, full);
            continue;
        }
        auto* file = new QTreeWidgetItem(item, {name, humanSize(f.size)});
        file->setData(0, kKindRole, File);
        file->setData(0, kPathRole, full);
        file->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        file->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);   // its entries
        file->setToolTip(0, tr("%1\nModified %2\nDouble-click to open it on the server; expand it to "
                               "open one of its HDUs")
                                .arg(full, QDateTime::fromSecsSinceEpoch(f.modified).toString(
                                               QStringLiteral("yyyy-MM-dd HH:mm"))));
    }
    if (listing.truncated) {
        auto* more = new QTreeWidgetItem(item, {tr("… (more entries not shown)")});
        more->setDisabled(true);
    }
    if (listing.entries.empty()) {
        auto* empty = new QTreeWidgetItem(item, {tr("(empty)")});
        empty->setDisabled(true);
    }
}

std::vector<QTreeWidgetItem*> ServerPanel::fileItems(ServerConnection* connection, int kind, const QString& path,
                                                     int hdu) const {
    std::vector<QTreeWidgetItem*> out;
    std::vector<QTreeWidgetItem*> stack;
    if (QTreeWidgetItem* files = filesItem(connection)) stack.push_back(files);
    while (!stack.empty()) {
        QTreeWidgetItem* it = stack.back();
        stack.pop_back();
        if (it->data(0, kKindRole).toInt() == kind && it->data(0, kPathRole).toString() == path &&
            (kind != Hdu || it->data(0, kHduRole).toInt() == hdu))
            out.push_back(it);
        for (int i = 0; i < it->childCount(); ++i) stack.push_back(it->child(i));
    }
    return out;
}

void ServerPanel::loadHdus(QTreeWidgetItem* item) {
    ServerConnection* c = connectionOf(item);
    if (!c) return;
    item->setData(0, kLoadedRole, true);
    qDeleteAll(item->takeChildren());
    auto* loading = new QTreeWidgetItem(item, {tr("Reading…")});
    loading->setDisabled(true);
    const QString path = item->data(0, kPathRole).toString();
    c->inBackground(this, std::chrono::seconds(30),
                    [this, c = QPointer<ServerConnection>(c), path](remote::RemoteClient& client) -> std::function<void()> {
                        remote::HduListing listing;
                        QString error;
                        try {
                            listing = client.listHdus(path.toStdString());
                        } catch (const std::exception& e) {
                            error = QString::fromStdString(e.what()).section(QLatin1Char('\n'), 0, 0);
                        }
                        return [this, c, path, listing = std::move(listing), error] {
                            if (c) fillHdus(c, path, listing, error);
                        };
                    });
}

void ServerPanel::fillHdus(ServerConnection* connection, const QString& path, const remote::HduListing& listing,
                           const QString& error) {
    for (QTreeWidgetItem* item : fileItems(connection, File, path)) {
        qDeleteAll(item->takeChildren());
        if (!error.isEmpty()) {
            auto* e = new QTreeWidgetItem(item, {tr("(%1)").arg(error)});
            e->setDisabled(true);
            item->setData(0, kLoadedRole, false);   // try again on the next expand
            continue;
        }
        for (const io::ImageFileEntry& entry : listing.hdus) {
            auto* h = new QTreeWidgetItem(item, {QString::fromStdString(entry.describe())});
            h->setData(0, kKindRole, Hdu);
            h->setData(0, kPathRole, path);
            h->setData(0, kHduRole, entry.index);
            if (entry.hasImageData()) {
                h->setToolTip(0, tr("Double-click to open only this entry on the server"));
            } else {
                h->setForeground(0, palette().brush(QPalette::Disabled, QPalette::Text));
                h->setToolTip(0, entry.isTable() ? tr("A table: not shown from a server yet") : tr("No image data"));
            }
        }
        if (listing.hdus.empty()) {
            auto* empty = new QTreeWidgetItem(item, {tr("(no entries)")});
            empty->setDisabled(true);
        }
    }
}

void ServerPanel::openFile(QTreeWidgetItem* item) {
    ServerConnection* c = connectionOf(item);
    if (!c || item->data(0, kOpeningRole).toBool()) return;   // already opening
    const int kind = item->data(0, kKindRole).toInt();
    const QString path = item->data(0, kPathRole).toString();
    const QString name = item->text(0);
    std::optional<int> hdu;
    if (kind == Hdu) hdu = item->data(0, kHduRole).toInt();
    item->setData(0, kOpeningRole, true);
    item->setText(0, tr("%1 (opening…)").arg(name));
    // Reading a big file on the server takes a while: a generous timeout,
    // on a connection of its own (tiles keep coming meanwhile). An entry
    // opens under the file's name, so it replaces the file's other view.
    c->inBackground(this, std::chrono::minutes(2),
                    [this, c = QPointer<ServerConnection>(c), kind, path, hdu, name](remote::RemoteClient& client)
                        -> std::function<void()> {
                        QString target, error;
                        try {
                            target = QString::fromStdString(client.openFile({path.toStdString(), "", hdu, {}}).name);
                        } catch (const std::exception& e) {
                            error = QString::fromStdString(e.what());
                        }
                        return [this, c, kind, path, hdu, name, target, error] {
                            if (!c) return;
                            // Find the item again (the tree may have changed) and restore it.
                            for (QTreeWidgetItem* it : fileItems(c, kind, path, hdu.value_or(-1))) {
                                it->setText(0, name);
                                it->setData(0, kOpeningRole, false);
                            }
                            if (!error.isEmpty()) {
                                // The first line says it; the reader's details (cfitsio's
                                // stack) go under Show Details.
                                QMessageBox box(QMessageBox::Warning, tr("Open %1").arg(name),
                                                error.section(QLatin1Char('\n'), 0, 0), QMessageBox::Ok, this);
                                if (error.contains(QLatin1Char('\n'))) box.setDetailedText(error);
                                box.exec();
                                return;
                            }
                            refresh(c);
                            emit targetActivated(c, target);
                        };
                    });
}

void ServerPanel::refresh(ServerConnection* connection) {
    QTreeWidgetItem* item = itemOf(connection);
    if (!item) return;
    std::vector<remote::TargetSummary> targets;
    try {
        targets = connection->targets();
    } catch (const std::exception& e) {
        item->setToolTip(0, QString::fromLocal8Bit(e.what()));
        return;
    }
    // Replace the targets; the Files branch stays (last).
    for (int i = item->childCount() - 1; i >= 0; --i)
        if (!item->child(i)->data(0, kTargetRole).toString().isEmpty()) delete item->takeChild(i);
    int at = 0;
    for (const remote::TargetSummary& t : targets) {
        const QString name = QString::fromStdString(t.name);
        auto* child = new QTreeWidgetItem({name, QString::number(t.layers.size())});
        item->insertChild(at++, child);
        child->setData(0, kTargetRole, name);
        const QString source = QString::fromStdString(t.source);
        child->setToolTip(0, source == QLatin1String("file") ? tr("A file open in that viewer")
                             : source.startsWith(QLatin1String("file:"))
                                 ? tr("%1, opened on the server; double-click to show").arg(source.mid(5))
                                 : tr("Double-click to show"));
    }
    item->setExpanded(true);
}

void ServerPanel::disconnectSelected() {
    QTreeWidgetItem* current = tree_->currentItem();
    while (current && current->parent()) current = current->parent();
    if (current && current->data(0, kJobRole).isValid()) {   // still connecting: cancel
        delete static_cast<ServerJob*>(current->data(0, kJobRole).value<void*>());
        delete current;
        return;
    }
    ServerConnection* c = connectionOf(tree_->currentItem());
    if (!c) return;
    emit disconnecting(c);
    delete itemOf(c);
    std::erase_if(connections_, [c](const std::unique_ptr<ServerConnection>& p) { return p.get() == c; });
}

ServerConnection* ServerPanel::connectionOf(QTreeWidgetItem* item) const {
    while (item && item->parent()) item = item->parent();
    return item ? static_cast<ServerConnection*>(item->data(0, kConnectionRole).value<void*>()) : nullptr;
}

QTreeWidgetItem* ServerPanel::itemOf(ServerConnection* connection) const {
    for (int i = 0; i < tree_->topLevelItemCount(); ++i)
        if (connectionOf(tree_->topLevelItem(i)) == connection) return tree_->topLevelItem(i);
    return nullptr;
}

} // namespace fv::app
