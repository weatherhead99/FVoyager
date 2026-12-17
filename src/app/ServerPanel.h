#pragma once
// The Servers dock (docs/DESIGN.md §8, Headless server): connections to
// servers whose data the window pulls, each with its targets. Double-click a
// target to show it.

#include "fv/core/remote/ConnectionFile.h"
#include "fv/core/remote/RemoteApi.h"

#include <QDialog>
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

    QComboBox* host_ = nullptr;
    QListWidget* list_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* ok_ = nullptr;
    std::vector<remote::ConnectionInfo> found_;
    QString foundHost_;
    remote::ConnectionInfo chosen_;
};

class ServerPanel : public QWidget {
    Q_OBJECT

public:
    explicit ServerPanel(QWidget* parent = nullptr);
    ~ServerPanel() override;

    /// Asks for a host and server and connects; false if cancelled or failed
    /// (the failure is reported).
    bool connectToServer();
    const std::vector<std::unique_ptr<ServerConnection>>& connections() const { return connections_; }

signals:
    /// A target was double-clicked.
    void targetActivated(ServerConnection* connection, const QString& target);
    /// A target on a connected server changed (from its events).
    void serverTargetChanged(ServerConnection* connection, const QString& target, remote::TargetEvent event);
    /// A connection is about to be closed (Disconnect): drop what uses it.
    void disconnecting(ServerConnection* connection);

private:
    void refresh(ServerConnection* connection);
    void disconnectSelected();
    ServerConnection* connectionOf(QTreeWidgetItem* item) const;
    QTreeWidgetItem* itemOf(ServerConnection* connection) const;

    QTreeWidget* tree_ = nullptr;
    QPushButton* disconnect_ = nullptr;
    QPushButton* refresh_ = nullptr;
    std::vector<std::unique_ptr<ServerConnection>> connections_;
};

} // namespace fv::app
