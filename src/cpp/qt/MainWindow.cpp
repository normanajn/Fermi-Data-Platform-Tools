// MainWindow.cpp - fdp-qt main window.
#include "MainWindow.hpp"

#include "DeclareDialog.hpp"
#include "Job.hpp"
#include "MetaCatBrowser.hpp"
#include "MetadataPanel.hpp"
#include "RemoteBrowser.hpp"
#include "SettingsDialog.hpp"
#include "TokenStatusWidget.hpp"
#include "TransferQueue.hpp"

#include <fdp/diag.hpp>
#include <fdp/error.hpp>

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QTabWidget>
#include <QTableWidget>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

// ------------------------------------------------------------ LocalModel

QStringList LocalModel::mimeTypes() const { return {kFdpPathsMime, "text/uri-list"}; }

bool LocalModel::canDropMimeData(const QMimeData *data, Qt::DropAction, int, int, const QModelIndex &) const {
    return data->hasFormat(kFdpPathsMime);
}

bool LocalModel::dropMimeData(const QMimeData *data, Qt::DropAction, int, int, const QModelIndex &parent) {
    if (!data->hasFormat(kFdpPathsMime)) return false;
    QStringList paths = QString::fromUtf8(data->data(kFdpPathsMime)).split('\n', Qt::SkipEmptyParts);
    QString dir = parent.isValid() ? (isDir(parent) ? filePath(parent) : fileInfo(parent).absolutePath()) : rootPath();
    emit remoteDropped(paths, dir);
    return true;
}

Qt::ItemFlags LocalModel::flags(const QModelIndex &index) const {
    Qt::ItemFlags f = QFileSystemModel::flags(index);
    f |= Qt::ItemIsDragEnabled;
    if (isDir(index)) f |= Qt::ItemIsDropEnabled;
    return f;
}

// ------------------------------------------------------------ MainWindow

MainWindow::MainWindow(std::shared_ptr<fdp::Client> client, const QString &remotePath, const QString &localPath,
                       QWidget *parent)
    : QMainWindow(parent), client_(std::move(client)), relay_(new TokenRelay) {
    setWindowTitle(tr("FDP Transfer - Fermi Data Platform"));
    resize(1400, 900);
    relay_->setParent(this);

    // htgettoken: never block on a terminal; show device URLs in the GUI.
    client_->tokens().set_login_mode(true, true);
    sink_->relay = relay_;
    installTokenOutput();
    connect(relay_, &TokenRelay::line, this, &MainWindow::htgettokenLine, Qt::QueuedConnection);

    // ---- local pane
    auto *localPane = new QWidget;
    auto *ll = new QVBoxLayout(localPane);
    ll->setContentsMargins(0, 0, 0, 0);
    auto *lbar = new QHBoxLayout;
    localPath_ = new QLineEdit;
    auto *lup = new QToolButton;
    lup->setIcon(style()->standardIcon(QStyle::SP_FileDialogToParent));
    lbar->addWidget(new QLabel(tr("Local:")));
    lbar->addWidget(localPath_, 1);
    lbar->addWidget(lup);
    ll->addLayout(lbar);
    localModel_ = new LocalModel(this);
    localModel_->setReadOnly(false);   // drops are filtered by canDropMimeData; nothing is moved
    localModel_->setRootPath(QDir::rootPath());
    localView_ = new QTreeView;
    localView_->setModel(localModel_);
    localView_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    localView_->setDragEnabled(true);
    localView_->setAcceptDrops(true);
    localView_->setDragDropMode(QAbstractItemView::DragDrop);
    localView_->setDefaultDropAction(Qt::CopyAction);
    localView_->setSortingEnabled(true);
    localView_->sortByColumn(0, Qt::AscendingOrder);
    localView_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    ll->addWidget(localView_, 1);
    auto setLocal = [this](const QString &dir) {
        localView_->setRootIndex(localModel_->index(dir));
        localPath_->setText(QDir::toNativeSeparators(dir));
    };
    setLocal(localPath.isEmpty() ? QDir::homePath() : localPath);
    connect(localPath_, &QLineEdit::returnPressed, this, [this, setLocal] {
        QString d = QDir::fromNativeSeparators(localPath_->text());
        if (QFileInfo(d).isDir()) setLocal(d);
    });
    connect(lup, &QToolButton::clicked, this, [this, setLocal] {
        QDir d(localDirectory());
        if (d.cdUp()) setLocal(d.absolutePath());
    });
    connect(localView_, &QTreeView::doubleClicked, this, [this, setLocal](const QModelIndex &i) {
        if (localModel_->isDir(i)) setLocal(localModel_->filePath(i));
    });
    connect(localModel_, &LocalModel::remoteDropped, this, &MainWindow::download);

    // ---- remote pane
    remote_ = new RemoteBrowser(client_);
    connect(remote_, &RemoteBrowser::downloadRequested, this, [this](const QStringList &p) { download(p, localDirectory()); });
    connect(remote_, &RemoteBrowser::uploadRequested, this, &MainWindow::upload);
    connect(remote_, &RemoteBrowser::declareRequested, this, &MainWindow::declare);
    connect(remote_, &RemoteBrowser::logLine, this, &MainWindow::log);
    connect(remote_, &RemoteBrowser::statusMessage, this, [this](const QString &m) { statusBar()->showMessage(m, 8000); });

    auto *top = new QSplitter(Qt::Horizontal);
    top->addWidget(localPane);
    top->addWidget(remote_);
    top->setStretchFactor(0, 1);
    top->setStretchFactor(1, 1);

    // ---- bottom tabs
    tabs_ = new QTabWidget;
    queue_ = new TransferQueue(client_);
    metadata_ = new MetadataPanel(client_);
    metacat_ = new MetaCatBrowser(client_);
    log_ = new QPlainTextEdit;
    log_->setReadOnly(true);
    log_->setMaximumBlockCount(5000);
    tabs_->addTab(queue_, tr("Transfers"));
    tabs_->addTab(metadata_, tr("Metadata"));
    tabs_->addTab(metacat_, tr("MetaCat"));
    tabs_->addTab(log_, tr("Log"));
    connect(queue_, &TransferQueue::logLine, this, &MainWindow::log);
    connect(queue_, &TransferQueue::transferFinished, this, [this](int id, bool ok, const QString &summary) {
        log(tr("transfer %1 %2: %3").arg(id).arg(ok ? tr("finished") : tr("ended with errors")).arg(summary));
        remote_->refresh();
        token_->refresh();
    });
    connect(metadata_, &MetadataPanel::logLine, this, &MainWindow::log);
    connect(metacat_, &MetaCatBrowser::logLine, this, &MainWindow::log);
    connect(metacat_, &MetaCatBrowser::openStoragePath, remote_, &RemoteBrowser::navigate);
    connect(remote_, &RemoteBrowser::currentEntryChanged, metadata_, &MetadataPanel::showEntry);
    connect(tabs_, &QTabWidget::currentChanged, this, [this](int i) {
        static bool loaded = false;
        if (tabs_->widget(i) == metacat_ && !loaded) {
            loaded = true;
            metacat_->reload();
        }
    });

    auto *main = new QSplitter(Qt::Vertical);
    main->addWidget(top);
    main->addWidget(tabs_);
    main->setStretchFactor(0, 3);
    main->setStretchFactor(1, 2);
    setCentralWidget(main);

    // ---- toolbar and menus
    auto *tb = addToolBar(tr("Main"));
    tb->setMovable(false);
    tb->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    QAction *dl = tb->addAction(style()->standardIcon(QStyle::SP_ArrowDown), tr("Download"), this, &MainWindow::downloadSelected);
    dl->setToolTip(tr("Download the selected FDP items into the local directory"));
    QAction *ul = tb->addAction(style()->standardIcon(QStyle::SP_ArrowUp), tr("Upload"), this, &MainWindow::uploadSelected);
    ul->setToolTip(tr("Upload the selected local items into the FDP directory"));
    tb->addSeparator();
    tb->addAction(style()->standardIcon(QStyle::SP_FileDialogInfoView), tr("Declare..."), this,
                  [this] { declare(remote_->selectedPaths()); });
    tb->addAction(style()->standardIcon(QStyle::SP_MessageBoxInformation), tr("Diagnostics"), this, &MainWindow::diagnostics);
    tb->addSeparator();
    token_ = new TokenStatusWidget(client_);
    connect(token_, &TokenStatusWidget::logLine, this, &MainWindow::log);
    connect(remote_, &RemoteBrowser::pathChanged, token_, &TokenStatusWidget::followPath);
    token_->followPath(remote_->currentPath());
    tb->addWidget(token_);

    QMenu *file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("Settings..."), QKeySequence::Preferences, this, &MainWindow::settings);
    file->addSeparator();
    file->addAction(tr("Quit"), QKeySequence::Quit, this, &QWidget::close);
    QMenu *transfer = menuBar()->addMenu(tr("&Transfer"));
    transfer->addAction(dl);
    transfer->addAction(ul);
    transfer->addAction(tr("Cancel selected"), queue_, &TransferQueue::cancelSelected);
    transfer->addAction(tr("Retry selected"), queue_, &TransferQueue::retrySelected);
    transfer->addAction(tr("Clear finished"), queue_, &TransferQueue::clearFinished);
    QMenu *help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("Diagnostics"), this, &MainWindow::diagnostics);
    help->addAction(tr("About FDP Transfer"), this, &MainWindow::about);

    statusBar()->showMessage(tr("libfdp %1 - %2").arg(fdp::version(), QString::fromStdString(client_->config().webdav_url)));
    remote_->navigate(remotePath.isEmpty() ? QString::fromStdString(client_->config().public_path) : remotePath);
    log(tr("fdp-qt started; configuration: %1")
            .arg(client_->config().sources.empty() ? tr("defaults + environment")
                                                   : QString::fromStdString(client_->config().sources.front())));
}

QString MainWindow::localDirectory() const {
    QModelIndexList sel = localView_->selectionModel()->selectedRows(0);
    if (sel.size() == 1 && localModel_->isDir(sel.front())) return localModel_->filePath(sel.front());
    return localModel_->filePath(localView_->rootIndex());
}

QStringList MainWindow::localSelection() const {
    QStringList out;
    for (const auto &i : localView_->selectionModel()->selectedRows(0)) out << localModel_->filePath(i);
    return out;
}

void MainWindow::log(const QString &line) {
    log_->appendPlainText(QDateTime::currentDateTime().toString("HH:mm:ss  ") + line);
}

void MainWindow::htgettokenLine(const QString &line) {
    log(QStringLiteral("htgettoken: ") + line);
    static const QRegularExpression url(QStringLiteral("https://\\S+"));
    auto m = url.match(line);
    if (m.hasMatch() && m.captured(0) != lastUrl_ && !m.captured(0).contains("htvault")) {
        lastUrl_ = m.captured(0);
        showLoginUrl(lastUrl_);
    }
}

void MainWindow::showLoginUrl(const QString &url) {
    auto *box = new QMessageBox(QMessageBox::Information, tr("Token login"),
                                tr("htgettoken needs you to authenticate in a browser.<br><br>"
                                   "<a href=\"%1\">%1</a><br><br>The transfer continues automatically once you "
                                   "have logged in.")
                                    .arg(url.toHtmlEscaped()),
                                QMessageBox::Close, this);
    box->setTextFormat(Qt::RichText);
    box->setTextInteractionFlags(Qt::TextBrowserInteraction);
    QPushButton *open = box->addButton(tr("Open browser"), QMessageBox::ActionRole);
    connect(open, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setModal(false);
    box->show();
}

void MainWindow::downloadSelected() {
    QStringList paths = remote_->selectedPaths();
    if (paths.isEmpty()) {
        statusBar()->showMessage(tr("Select FDP files or directories to download"), 5000);
        return;
    }
    download(paths, localDirectory());
}

void MainWindow::uploadSelected() {
    QStringList paths = localSelection();
    if (paths.isEmpty()) {
        statusBar()->showMessage(tr("Select local files or directories to upload"), 5000);
        return;
    }
    upload(paths, remote_->targetDirectory());
}

void MainWindow::download(const QStringList &remotePaths, const QString &localDir) {
    if (remotePaths.isEmpty()) return;
    TransferSpec s;
    s.kind = TransferSpec::Kind::Get;
    s.sources = remotePaths;
    s.destination = localDir.endsWith('/') ? localDir : localDir + '/';
    s.recursive = true;
    s.skip_existing = true;
    queue_->enqueue(s);
    tabs_->setCurrentWidget(queue_);
    log(tr("download %1 -> %2").arg(remotePaths.join(", "), localDir));
}

void MainWindow::upload(const QStringList &localPaths, const QString &remoteDir) {
    if (localPaths.isEmpty()) return;
    QMessageBox ask(QMessageBox::Question, tr("Upload"),
                    tr("Upload %n item(s) to %1?", nullptr, int(localPaths.size())).arg(remoteDir),
                    QMessageBox::NoButton, this);
    ask.setInformativeText(tr("dCache does not overwrite files. Existing files are skipped unless you choose Replace."));
    QPushButton *skip = ask.addButton(tr("Upload (skip existing)"), QMessageBox::AcceptRole);
    QPushButton *replace = ask.addButton(tr("Replace existing"), QMessageBox::DestructiveRole);
    ask.addButton(QMessageBox::Cancel);
    ask.exec();
    if (ask.clickedButton() != skip && ask.clickedButton() != replace) return;
    TransferSpec s;
    s.kind = TransferSpec::Kind::Put;
    s.sources = localPaths;
    s.destination = remoteDir.endsWith('/') ? remoteDir : remoteDir + '/';
    s.recursive = true;
    s.replace = ask.clickedButton() == replace;
    s.skip_existing = !s.replace;
    queue_->enqueue(s);
    tabs_->setCurrentWidget(queue_);
    log(tr("upload %1 -> %2").arg(localPaths.join(", "), remoteDir));
}

void MainWindow::declare(const QStringList &remotePaths) {
    if (remotePaths.isEmpty()) {
        statusBar()->showMessage(tr("Select FDP files or a directory to declare"), 5000);
        return;
    }
    auto *dlg = new DeclareDialog(client_, remotePaths, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    connect(dlg, &DeclareDialog::logLine, this, &MainWindow::log);
    connect(dlg, &QDialog::finished, metacat_, &MetaCatBrowser::updateSession);
    dlg->show();
}

void MainWindow::diagnostics() {
    auto *dlg = new QDialog(this);
    dlg->setWindowTitle(tr("Diagnostics"));
    dlg->resize(900, 480);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    auto *layout = new QVBoxLayout(dlg);
    auto *table = new QTableWidget(0, 4);
    table->setHorizontalHeaderLabels({tr("Status"), tr("Check"), tr("Time"), tr("Detail")});
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->hide();
    layout->addWidget(table, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, dlg, &QDialog::reject);
    layout->addWidget(buttons);
    dlg->show();
    QString path = remote_->currentPath();
    auto client = client_;
    auto *job = new Job([client, path](Job &) -> QVariant {
        auto checks = fdp::run_diagnostics(*client, path.toStdString());
        return QString::fromStdString(fdp::checks_to_json(checks));
    });
    QPointer<QTableWidget> t = table;
    connect(job, &Job::finished, this, [t](const QVariant &v) {
        if (!t) return;
        for (const auto &c : QJsonDocument::fromJson(v.toString().toUtf8()).array()) {
            QJsonObject o = c.toObject();
            int r = t->rowCount();
            t->insertRow(r);
            auto *st = new QTableWidgetItem(o["status"].toString());
            QString s = o["status"].toString();
            st->setForeground(s == "ok" ? QColor(0, 140, 0) : s == "FAIL" ? Qt::red : s == "warn" ? QColor(200, 120, 0) : Qt::gray);
            t->setItem(r, 0, st);
            t->setItem(r, 1, new QTableWidgetItem(o["name"].toString()));
            t->setItem(r, 2, new QTableWidgetItem(QString::number(o["seconds"].toDouble(), 'f', 2) + " s"));
            auto *d = new QTableWidgetItem(o["detail"].toString());
            d->setToolTip(o["detail"].toString());
            t->setItem(r, 3, d);
        }
        t->resizeColumnsToContents();
    });
    connect(job, &Job::failed, this, [this](const QString &e) { log(tr("diagnostics failed: %1").arg(e)); });
    job->go();
}

void MainWindow::settings() {
    if (queue_->active() > 0) {
        QMessageBox::information(this, tr("Settings"), tr("Wait for the running transfers to finish before changing settings."));
        return;
    }
    SettingsDialog dlg(client_->config(), this);
    if (dlg.exec() != QDialog::Accepted) return;
    try {
        fdp::Config cfg = dlg.result();
        QString path = dlg.savePath();
        if (!path.endsWith(".yaml") && !path.endsWith(".yml"))
            throw fdp::Error(fdp::ErrorCode::Usage, ("settings are saved as YAML; choose a .yaml file, not " + path).toStdString());
        fdp::Config fileCfg = dlg.fileResult(path.toStdString());
        QSaveFile f(path);
        QDir().mkpath(QFileInfo(dlg.savePath()).absolutePath());
        if (!f.open(QIODevice::WriteOnly) ||
            f.write(QByteArray::fromStdString("# Written by fdp-qt " + std::string(fdp::version()) + "\n" + fileCfg.to_yaml())) < 0 ||
            !f.commit())
            throw fdp::Error(fdp::ErrorCode::Generic, ("cannot write " + dlg.savePath()).toStdString());
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        client_->reconfigure(cfg);   // keeps the login mode and the output callback
        token_->reloadRoles();
        remote_->refresh();
        log(tr("settings saved to %1").arg(dlg.savePath()));
    } catch (const std::exception &e) {
        QMessageBox::warning(this, tr("Settings"), QString::fromStdString(e.what()));
    }
}

void MainWindow::about() {
    QMessageBox::about(this, tr("About FDP Transfer"),
                       tr("<h3>FDP Transfer %1</h3>"
                          "<p>File transfer and metadata browser for the Fermi Data Platform.</p>"
                          "<p>libfdp %1 &middot; Qt %2 &middot; XRootD support: %3</p>"
                          "<p>Storage: %4<br>MetaCat: %5</p>"
                          "<p>Dependencies: Qt6, libcurl, OpenSSL, Boost (JSON, PropertyTree), yaml-cpp, "
                          "XRootD client (optional), htgettoken.</p>")
                           .arg(fdp::version(), qVersion(), fdp::xrootd_available() ? tr("yes") : tr("no"),
                                QString::fromStdString(client_->config().webdav_url),
                                QString::fromStdString(client_->config().metacat_url)));
}

void MainWindow::showTab(const QString &name) {
    for (int i = 0; i < tabs_->count(); ++i)
        if (tabs_->tabText(i).compare(name, Qt::CaseInsensitive) == 0) tabs_->setCurrentIndex(i);
}

void MainWindow::selectRemote(const QString &name) { remote_->select(name); }

void MainWindow::installTokenOutput() {
    std::shared_ptr<TokenSink> sink = sink_;
    client_->tokens().set_output_callback([sink](const std::string &line) {
        std::lock_guard<std::mutex> lock(sink->mutex);
        if (sink->relay) emit sink->relay->line(QString::fromStdString(line));   // queued to the GUI thread
    });
}

void MainWindow::disconnectTokenOutput() {
    std::lock_guard<std::mutex> lock(sink_->mutex);
    sink_->relay = nullptr;
}

MainWindow::~MainWindow() { disconnectTokenOutput(); }

void MainWindow::closeEvent(QCloseEvent *event) {
    if (queue_->active() > 0 &&
        QMessageBox::question(this, tr("Quit"), tr("Transfers are still running. Cancel them and quit?")) != QMessageBox::Yes) {
        event->ignore();
        return;
    }
    for (int i = 0; i < queue_->transferModel()->rowCount(); ++i) {
        const auto &r = queue_->transferModel()->at(i);
        if (r.job) r.job->cancel();
    }
    client_->tokens().set_output_callback({});
    disconnectTokenOutput();   // also for token managers retired by Settings
    event->accept();
}
