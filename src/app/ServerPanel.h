#pragma once
// The Servers dock (docs/DESIGN.md §8, Headless server): connections to
// servers whose data the window pulls, each with its targets. Double-click a
// target to show it.

#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/RemoteApi.h"

#include <QDialog>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <memory>
#include <vector>

class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

namespace fv::app {

class ServerConnection;
class ServerJob;

/// File ▸ Connect to Server…: a host (empty: this computer), the servers
/// running there, one picked.
class ConnectDialog : public QDialog {
    Q_OBJECT

public:
    explicit ConnectDialog(QWidget* parent = nullptr);
    QString host() const;
    /// The picked server; valid after exec() returned Accepted.
    const remote::ConnectionInfo& server() const { return chosen_; }

private:
    void findServers();
    void showServers(const QString& host, std::vector<remote::ConnectionInfo> servers);

    QComboBox* host_ = nullptr;
    QListWidget* list_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* ok_ = nullptr;
    QPushButton* find_ = nullptr;
    QPointer<ServerJob> job_;   ///< a listing in progress
    std::vector<remote::ConnectionInfo> found_;
    QString foundHost_;
    remote::ConnectionInfo chosen_;
};

class ServerPanel : public QWidget {
    Q_OBJECT

public:
    explicit ServerPanel(QWidget* parent = nullptr);
    ~ServerPanel() override;

    /// Asks for a host and server and starts connecting: the server shows
    /// as "(connecting…)" until it answers; a failure is reported.
    void connectToServer();
    const std::vector<std::unique_ptr<ServerConnection>>& connections() const { return connections_; }

signals:
    /// A target was double-clicked.
    void targetActivated(ServerConnection* connection, const QString& target);
    /// A target on a connected server changed (from its events).
    void serverTargetChanged(ServerConnection* connection, const QString& target, remote::TargetEvent event);
    /// A connection is about to be closed (Disconnect): drop what uses it.
    void disconnecting(ServerConnection* connection);
    /// A dropped tunnel is back; `restarted`: the server is a new process.
    /// Events were missed meanwhile: refetch what is shown from it.
    void serverReconnected(ServerConnection* connection, bool restarted);

private:
    void addConnection(std::unique_ptr<ServerConnection> connection);
    void refresh(ServerConnection* connection);
    /// A "Files" branch under the connection with the server's roots.
    void addFiles(ServerConnection* connection, const remote::FileListing& roots);
    /// Lists a directory item's entries (once, when first expanded).
    void loadDirectory(QTreeWidgetItem* item);
    void fillDirectory(ServerConnection* connection, const QString& path, const remote::FileListing& listing,
                       const QString& error);
    /// Opens a file item on the server and shows it.
    void openFile(QTreeWidgetItem* item);
    /// Lists a file item's entries (HDUs, datasets) under it, when first expanded.
    void loadHdus(QTreeWidgetItem* item);
    void fillHdus(ServerConnection* connection, const QString& path, const remote::HduListing& listing,
                  const QString& error);
    /// The file browser's items of `kind` at `path` (and, for entries, `hdu`).
    std::vector<QTreeWidgetItem*> fileItems(ServerConnection* connection, int kind, const QString& path,
                                            int hdu = -1) const;
    QTreeWidgetItem* filesItem(ServerConnection* connection) const;
    void disconnectSelected();
    ServerConnection* connectionOf(QTreeWidgetItem* item) const;
    QTreeWidgetItem* itemOf(ServerConnection* connection) const;

    QTreeWidget* tree_ = nullptr;
    QPushButton* disconnect_ = nullptr;
    QPushButton* refresh_ = nullptr;
    std::vector<std::unique_ptr<ServerConnection>> connections_;
};

} // namespace fv::app
