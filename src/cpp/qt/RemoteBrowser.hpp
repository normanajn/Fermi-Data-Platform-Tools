// RemoteBrowser.hpp - lazily loaded tree of an FDP directory with drag and drop.
#pragma once

#include <fdp/client.hpp>

#include <QJsonObject>
#include <QStandardItemModel>
#include <QWidget>

#include <functional>
#include <memory>

class QLineEdit;
class QTreeView;
class QLabel;

inline constexpr const char *kFdpPathsMime = "application/x-fdp-paths";

// Model accepting local file drops (text/uri-list) and producing FDP path
// drags (application/x-fdp-paths).
class RemoteModel : public QStandardItemModel {
    Q_OBJECT
public:
    enum Roles { PathRole = Qt::UserRole + 1, IsDirRole, LoadedRole, EntryRole };
    using QStandardItemModel::QStandardItemModel;
    QStringList mimeTypes() const override;
    QMimeData *mimeData(const QModelIndexList &indexes) const override;
    bool canDropMimeData(const QMimeData *data, Qt::DropAction, int, int, const QModelIndex &) const override;
    bool dropMimeData(const QMimeData *data, Qt::DropAction, int, int, const QModelIndex &parent) override;
    Qt::DropActions supportedDropActions() const override { return Qt::CopyAction; }
    Qt::DropActions supportedDragActions() const override { return Qt::CopyAction; }
    // Name column tooltip: the token reads/writes of the row's path would use.
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QString rootPath;
    std::function<QString(const QString &path)> tokenTip;

signals:
    void filesDropped(const QStringList &localPaths, const QString &remoteDir);
};

class RemoteBrowser : public QWidget {
    Q_OBJECT
public:
    RemoteBrowser(std::shared_ptr<fdp::Client> client, QWidget *parent = nullptr);
    // Paths handed out by the browser (currentPath, selectedPaths, the
    // signals, drag data) are addresses: bare namespace paths on the
    // configured endpoint, full URLs after navigating to an explicit URL on
    // another server or protocol, so every later operation goes there too.
    QString currentPath() const { return model_->rootPath; }
    QStringList selectedPaths() const;
    // Directory to drop uploads into: the selected directory, else the current path.
    QString targetDirectory() const;

public slots:
    void navigate(const QString &path);
    void refresh();
    void select(const QString &name);   // select a top-level entry by name

public:
    // "read: <token> / write: <token>" for path, computed from the tokens on
    // disk without running htgettoken (TokenManager::choose).
    QString tokenTip(const QString &path) const;
    bool eventFilter(QObject *obj, QEvent *ev) override;

signals:
    void selectionChanged(const QStringList &paths);
    void currentEntryChanged(const QJsonObject &entry);   // single selection, file or dir
    void downloadRequested(const QStringList &remotePaths);
    void uploadRequested(const QStringList &localPaths, const QString &remoteDir);
    void declareRequested(const QStringList &remotePaths);
    void statusMessage(const QString &text);
    void pathChanged(const QString &path);
    void logLine(const QString &line);

private:
    QString address(const std::string &nsPath) const;   // namespace path -> address
    std::string nsPath(const QString &address) const;   // address -> namespace path
    void loadChildren(QStandardItem *parent, const QString &path);
    QList<QStandardItem *> makeRow(const QJsonObject &e);
    static QStandardItem *placeholder(const QString &text);
    void contextMenu(const QPoint &pos);
    void newFolder();
    void removeSelected();

    std::shared_ptr<fdp::Client> client_;
    fdp::Location endpoint_;            // protocol and server of an explicit URL
    bool explicitEndpoint_ = false;     // false: the configured default endpoint
    RemoteModel *model_;
    QTreeView *view_;
    QLineEdit *path_;
    QLabel *status_;
};
