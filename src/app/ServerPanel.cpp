#include "ServerPanel.h"

#include "ServerConnection.h"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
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
#include <exception>

namespace fv::app {

namespace {

const QString kHostsKey = QStringLiteral("servers/recentHosts");
constexpr int kConnectionRole = Qt::UserRole;      // top-level items: ServerConnection*
constexpr int kTargetRole = Qt::UserRole + 1;      // children: target name

/// Busy cursor while ssh runs.
struct BusyCursor {
    BusyCursor() { QApplication::setOverrideCursor(Qt::WaitCursor); }
    ~BusyCursor() { QApplication::restoreOverrideCursor(); }
};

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
    auto* find = new QPushButton(tr("&Find Servers"), this);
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
    status_->repaint();
    QString error;
    std::optional<std::vector<remote::ConnectionInfo>> servers;
    {
        const BusyCursor busy;
        servers = ServerConnection::list(host, &error);
    }
    if (!servers) {
        status_->setText(error);
        return;
    }
    foundHost_ = host;
    found_ = std::move(*servers);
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
        const QString target = item->data(0, kTargetRole).toString();
        if (ServerConnection* c = connectionOf(item); c && !target.isEmpty()) emit targetActivated(c, target);
    });
}

ServerPanel::~ServerPanel() = default;

bool ServerPanel::connectToServer() {
    ConnectDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted || dialog.server().commandPort == 0) return false;
    QString error;
    std::unique_ptr<ServerConnection> c;
    {
        const BusyCursor busy;
        c = ServerConnection::open(dialog.host(), dialog.server(), &error);   // owned here, no parent
    }
    if (!c) {
        QMessageBox::warning(this, tr("Connect to Server"), error);
        return false;
    }
    ServerConnection* raw = c.get();
    connections_.push_back(std::move(c));
    auto* item = new QTreeWidgetItem(tree_, {raw->label()});
    item->setData(0, kConnectionRole, QVariant::fromValue(static_cast<void*>(raw)));
    item->setToolTip(0, tr("%1, pid %2%3")
                            .arg(QString::fromStdString(raw->info().server))
                            .arg(raw->info().pid)
                            .arg(raw->host().isEmpty() ? QString()
                                                       : tr("\nThrough an SSH tunnel: local ports %1 (commands), %2 (events)")
                                                             .arg(raw->localInfo().commandPort)
                                                             .arg(raw->localInfo().eventPort)));
    item->setExpanded(true);
    tree_->setCurrentItem(item);
    connect(raw, &ServerConnection::targetEvent, this, [this, raw](const QString& target, remote::TargetEvent e) {
        if (e != remote::TargetEvent::Updated) refresh(raw);   // added, removed: the list changes
        emit serverTargetChanged(raw, target, e);
    });
    connect(raw, &ServerConnection::healthChanged, this, [this, raw](const QString& problem) {
        QTreeWidgetItem* it = itemOf(raw);
        if (!it || it->foreground(0).color() == Qt::red) return;   // lost for good
        it->setText(0, problem.isEmpty() ? raw->label() : tr("%1 (not answering)").arg(raw->label()));
        it->setForeground(0, problem.isEmpty() ? QBrush() : QBrush(QColor(0xcc, 0x66, 0x00)));
        if (!problem.isEmpty()) it->setToolTip(0, problem);
    });
    connect(raw, &ServerConnection::lost, this, [this, raw](const QString& why) {
        if (QTreeWidgetItem* it = itemOf(raw)) {
            it->setText(0, tr("%1 (disconnected)").arg(raw->label()));
            it->setForeground(0, QBrush(Qt::red));
            it->setToolTip(0, why);
        }
    });
    refresh(raw);
    return true;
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
    qDeleteAll(item->takeChildren());
    for (const remote::TargetSummary& t : targets) {
        const QString name = QString::fromStdString(t.name);
        auto* child = new QTreeWidgetItem(item, {name, QString::number(t.layers.size())});
        child->setData(0, kTargetRole, name);
        child->setToolTip(0, t.source == "file" ? tr("A file open in that viewer") : tr("Double-click to show"));
    }
    item->setExpanded(true);
}

void ServerPanel::disconnectSelected() {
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
