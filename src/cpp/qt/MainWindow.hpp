// MainWindow.hpp - fdp-qt main window: local and FDP panes, transfers, metadata, MetaCat, log.
#pragma once

#include <fdp/client.hpp>

#include <QFileSystemModel>
#include <QMainWindow>

#include <memory>
#include <mutex>

class MetaCatBrowser;
class MetadataPanel;
class QLineEdit;
class QPlainTextEdit;
class QTabWidget;
class QTreeView;
class RemoteBrowser;
class TokenStatusWidget;
class TransferQueue;

// Local file system model that accepts FDP path drags (downloads) and never
// moves local files.
class LocalModel : public QFileSystemModel {
    Q_OBJECT
public:
    using QFileSystemModel::QFileSystemModel;
    QStringList mimeTypes() const override;
    bool canDropMimeData(const QMimeData *data, Qt::DropAction, int, int, const QModelIndex &) const override;
    bool dropMimeData(const QMimeData *data, Qt::DropAction, int, int, const QModelIndex &parent) override;
    Qt::DropActions supportedDropActions() const override { return Qt::CopyAction; }
    Qt::ItemFlags flags(const QModelIndex &index) const override;

signals:
    void remoteDropped(const QStringList &remotePaths, const QString &localDir);
};

// Bridges htgettoken output from worker threads to the GUI thread.
class TokenRelay : public QObject {
    Q_OBJECT
signals:
    void line(const QString &text);
};

// What the htgettoken output callbacks hold instead of a TokenRelay pointer:
// token managers retired by Settings keep their callback, and an htgettoken
// run can still be printing when the window is destroyed, so the window
// disconnects the sink (relay = nullptr) under the mutex before it goes.
struct TokenSink {
    std::mutex mutex;
    TokenRelay *relay = nullptr;
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(std::shared_ptr<fdp::Client> client, const QString &remotePath, const QString &localPath,
               QWidget *parent = nullptr);
    ~MainWindow() override;

public slots:
    void log(const QString &line);
    void downloadSelected();
    void uploadSelected();
    void download(const QStringList &remotePaths, const QString &localDir);
    void upload(const QStringList &localPaths, const QString &remoteDir);
    void declare(const QStringList &remotePaths);
    void diagnostics();
    void settings();
    void about();
    void showTab(const QString &name);
    void selectRemote(const QString &name);

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    QString localDirectory() const;
    QStringList localSelection() const;
    void showLoginUrl(const QString &url);
    void htgettokenLine(const QString &line);

    std::shared_ptr<fdp::Client> client_;
    LocalModel *localModel_;
    QTreeView *localView_;
    QLineEdit *localPath_;
    RemoteBrowser *remote_;
    TransferQueue *queue_;
    MetadataPanel *metadata_;
    MetaCatBrowser *metacat_;
    QPlainTextEdit *log_;
    QTabWidget *tabs_;
    TokenStatusWidget *token_;
    TokenRelay *relay_;
    std::shared_ptr<TokenSink> sink_ = std::make_shared<TokenSink>();
    void installTokenOutput();
    void disconnectTokenOutput();
    QString lastUrl_;
};
