// RemoteBrowser.cpp - lazily loaded FDP directory tree.
#include "RemoteBrowser.hpp"

#include "Job.hpp"

#include <fdp/format.hpp>

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QStyle>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QVBoxLayout>

QStringList RemoteModel::mimeTypes() const { return {kFdpPathsMime, "text/uri-list"}; }

QMimeData *RemoteModel::mimeData(const QModelIndexList &indexes) const {
    QStringList paths;
    for (const auto &i : indexes)
        if (i.column() == 0) paths << i.data(PathRole).toString();
    auto *m = new QMimeData;
    m->setData(kFdpPathsMime, paths.join('\n').toUtf8());
    m->setText(paths.join('\n'));
    return m;
}

bool RemoteModel::canDropMimeData(const QMimeData *data, Qt::DropAction, int, int, const QModelIndex &) const {
    return data->hasUrls() && !data->hasFormat(kFdpPathsMime);
}

bool RemoteModel::dropMimeData(const QMimeData *data, Qt::DropAction, int, int, const QModelIndex &parent) {
    if (!data->hasUrls()) return false;
    QStringList local;
    for (const auto &u : data->urls())
        if (u.isLocalFile()) local << u.toLocalFile();
    if (local.isEmpty()) return false;
    QString dir = rootPath;
    if (parent.isValid()) {
        QModelIndex first = parent.siblingAtColumn(0);
        QString p = first.data(PathRole).toString();
        if (!p.isEmpty()) dir = first.data(IsDirRole).toBool() ? p : p.section('/', 0, -2);
    }
    if (dir.isEmpty()) return false;
    emit filesDropped(local, dir);
    return true;
}

QVariant RemoteModel::data(const QModelIndex &index, int role) const {
    if (role == Qt::ToolTipRole && index.column() == 0 && tokenTip) {
        QString path = index.data(PathRole).toString();
        if (!path.isEmpty()) return tokenTip(path);
    }
    return QStandardItemModel::data(index, role);
}

QString RemoteBrowser::tokenTip(const QString &path) const {
    QString out = path;
    for (bool write : {false, true}) {
        QString line;
        try {
            fdp::Location loc = client_->location(path.toStdString());
            line = QString::fromStdString(client_->tokens()
                                              .choose(loc.path, write ? fdp::Access::Write : fdp::Access::Read,
                                                      loc.protocol == fdp::Protocol::WebDAV)
                                              .summary());
        } catch (const std::exception &e) {
            line = QString::fromStdString(e.what());
        }
        out += (write ? tr("\nwrite: ") : tr("\nread: ")) + line;
    }
    return out;
}

bool RemoteBrowser::eventFilter(QObject *obj, QEvent *ev) {
    if (obj == path_ && ev->type() == QEvent::ToolTip && !model_->rootPath.isEmpty())
        path_->setToolTip(tokenTip(model_->rootPath));
    return QWidget::eventFilter(obj, ev);
}

RemoteBrowser::RemoteBrowser(std::shared_ptr<fdp::Client> client, QWidget *parent)
    : QWidget(parent), client_(std::move(client)), model_(new RemoteModel(this)) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *bar = new QHBoxLayout;
    auto *up = new QToolButton;
    up->setIcon(style()->standardIcon(QStyle::SP_FileDialogToParent));
    up->setToolTip(tr("Parent directory"));
    auto *reload = new QToolButton;
    reload->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
    reload->setToolTip(tr("Refresh"));
    path_ = new QLineEdit;
    path_->setPlaceholderText(tr("/amsc/public, public/dune, https://..., root://..."));
    path_->installEventFilter(this);
    model_->tokenTip = [this](const QString &p) { return tokenTip(p); };
    bar->addWidget(new QLabel(tr("FDP:")));
    bar->addWidget(path_, 1);
    bar->addWidget(up);
    bar->addWidget(reload);
    layout->addLayout(bar);

    view_ = new QTreeView;
    view_->setModel(model_);
    view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view_->setDragEnabled(true);
    view_->setAcceptDrops(true);
    view_->setDropIndicatorShown(true);
    view_->setDragDropMode(QAbstractItemView::DragDrop);
    view_->setDefaultDropAction(Qt::CopyAction);
    view_->setUniformRowHeights(true);
    view_->setSortingEnabled(true);
    view_->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(view_, 1);
    status_ = new QLabel;
    layout->addWidget(status_);

    model_->setHorizontalHeaderLabels({tr("Name"), tr("Size"), tr("Modified"), tr("adler32")});
    view_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    view_->header()->setStretchLastSection(false);

    connect(path_, &QLineEdit::returnPressed, this, [this] { navigate(path_->text()); });
    connect(up, &QToolButton::clicked, this, [this] {
        std::string p = nsPath(model_->rootPath);
        auto slash = p.find_last_of('/');
        navigate(address(slash == 0 || slash == std::string::npos ? "/" : p.substr(0, slash)));
    });
    connect(reload, &QToolButton::clicked, this, &RemoteBrowser::refresh);
    connect(view_, &QTreeView::expanded, this, [this](const QModelIndex &idx) {
        QStandardItem *item = model_->itemFromIndex(idx.siblingAtColumn(0));
        if (item && !item->data(RemoteModel::LoadedRole).toBool())
            loadChildren(item, item->data(RemoteModel::PathRole).toString());
    });
    connect(view_, &QTreeView::doubleClicked, this, [this](const QModelIndex &idx) {
        QModelIndex first = idx.siblingAtColumn(0);
        if (first.data(RemoteModel::IsDirRole).toBool()) navigate(first.data(RemoteModel::PathRole).toString());
        else emit downloadRequested({first.data(RemoteModel::PathRole).toString()});
    });
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        QStringList paths = selectedPaths();
        emit selectionChanged(paths);
        QModelIndexList rows = view_->selectionModel()->selectedRows(0);
        if (rows.size() == 1)
            emit currentEntryChanged(rows.front().data(RemoteModel::EntryRole).toJsonObject());
    });
    connect(view_, &QWidget::customContextMenuRequested, this, &RemoteBrowser::contextMenu);
    connect(model_, &RemoteModel::filesDropped, this, &RemoteBrowser::uploadRequested);
}

QStringList RemoteBrowser::selectedPaths() const {
    QStringList out;
    for (const auto &i : view_->selectionModel()->selectedRows(0)) out << i.data(RemoteModel::PathRole).toString();
    return out;
}

QString RemoteBrowser::targetDirectory() const {
    QModelIndexList rows = view_->selectionModel()->selectedRows(0);
    if (rows.size() == 1 && rows.front().data(RemoteModel::IsDirRole).toBool())
        return rows.front().data(RemoteModel::PathRole).toString();
    return model_->rootPath;
}

// "loading..." / "(error)" rows: not selectable, not a drop target (they
// have no path; a drop on one used to upload to "/").
QStandardItem *RemoteBrowser::placeholder(const QString &text) {
    auto *item = new QStandardItem(text);
    item->setFlags(Qt::ItemIsEnabled);
    return item;
}

QList<QStandardItem *> RemoteBrowser::makeRow(const QJsonObject &e) {
    bool dir = e["type"].toString() == "dir";
    auto *name = new QStandardItem(style()->standardIcon(dir ? QStyle::SP_DirIcon : QStyle::SP_FileIcon),
                                   e["name"].toString());
    name->setData(address(e["path"].toString().toStdString()), RemoteModel::PathRole);
    name->setData(dir, RemoteModel::IsDirRole);
    name->setData(false, RemoteModel::LoadedRole);
    name->setData(e, RemoteModel::EntryRole);
    name->setEditable(false);
    name->setDropEnabled(dir);
    if (dir) name->appendRow(placeholder(tr("loading...")));
    qint64 size = qint64(e["size"].toDouble());
    auto *sz = new QStandardItem(dir ? QString() : QString::fromStdString(fdp::human_size(size)));
    sz->setData(size, Qt::UserRole);
    sz->setToolTip(dir ? QString() : QString::number(size) + " bytes");
    qint64 mt = qint64(e["mtime"].toDouble());
    auto *mod = new QStandardItem(mt ? QDateTime::fromSecsSinceEpoch(mt).toString("yyyy-MM-dd HH:mm") : QString());
    auto *cs = new QStandardItem(e["checksums"].toObject()["adler32"].toString());
    for (auto *i : {sz, mod, cs}) {
        i->setEditable(false);
        i->setDropEnabled(false);
    }
    return {name, sz, mod, cs};
}

QString RemoteBrowser::address(const std::string &nsPath) const {
    if (!explicitEndpoint_) return QString::fromStdString(nsPath);
    fdp::Location l = endpoint_;
    l.path = fdp::normalize_path(nsPath);
    return QString::fromStdString(l.url());
}

std::string RemoteBrowser::nsPath(const QString &addr) const { return client_->location(addr.toStdString()).path; }

void RemoteBrowser::navigate(const QString &pathIn) {
    QString text = pathIn.trimmed();
    if (text.isEmpty()) text = QString::fromStdString(client_->config().base_path);
    QString path;
    try {
        std::string t = text.toStdString();
        fdp::Location loc = client_->location(t);
        if (fdp::Location::looks_remote(t)) {
            // An explicit URL keeps its server and protocol for browsing and
            // for every operation on what is shown; one that names the
            // configured endpoint is the same as a bare path.
            fdp::Location dflt = client_->location(loc.path);
            explicitEndpoint_ = !(dflt.protocol == loc.protocol && dflt.server == loc.server);
            endpoint_ = loc;
        } else {
            explicitEndpoint_ = false;   // a bare path means the configured endpoint
        }
        path = address(loc.path);
    } catch (const std::exception &e) {
        emit statusMessage(QString::fromStdString(e.what()));
        return;
    }
    model_->rootPath = path;
    path_->setText(path);
    emit pathChanged(path);
    model_->removeRows(0, model_->rowCount());
    loadChildren(model_->invisibleRootItem(), path);
}

void RemoteBrowser::refresh() { navigate(model_->rootPath); }

void RemoteBrowser::select(const QString &name) {
    auto hits = model_->findItems(name, Qt::MatchExactly, 0);
    if (hits.isEmpty()) return;
    view_->selectionModel()->select(hits.front()->index(), QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    view_->scrollTo(hits.front()->index());
}

void RemoteBrowser::loadChildren(QStandardItem *parent, const QString &path) {
    parent->setData(true, RemoteModel::LoadedRole);
    status_->setText(tr("Listing %1 ...").arg(path));
    auto client = client_;
    auto *job = new Job([client, path](Job &) -> QVariant {
        return QString::fromStdString(fdp::entries_to_json(client->list(path.toStdString())));
    });
    // The parent item may be deleted (navigation) before the job finishes:
    // find it again by path.
    bool top = parent == model_->invisibleRootItem();
    connect(job, &Job::finished, this, [this, path, top](const QVariant &v) {
        QStandardItem *target = nullptr;
        if (top) {
            if (model_->rootPath != path) return;
            target = model_->invisibleRootItem();
        } else {
            auto hits = model_->match(model_->index(0, 0), RemoteModel::PathRole, path, 1,
                                      Qt::MatchExactly | Qt::MatchRecursive);
            if (hits.isEmpty()) return;
            target = model_->itemFromIndex(hits.front());
        }
        target->removeRows(0, target->rowCount());
        QJsonArray arr = QJsonDocument::fromJson(v.toString().toUtf8()).array();
        for (const auto &e : arr) target->appendRow(makeRow(e.toObject()));
        status_->setText(tr("%1: %n item(s)", nullptr, int(arr.size())).arg(path));
        if (top) view_->resizeColumnToContents(1);
    });
    connect(job, &Job::failed, this, [this, path, top](const QString &err, int code) {
        status_->setText(tr("%1: %2").arg(path, err));
        emit logLine(tr("list %1 failed: %2").arg(path, err));
        if (!top) {
            auto hits = model_->match(model_->index(0, 0), RemoteModel::PathRole, path, 1,
                                      Qt::MatchExactly | Qt::MatchRecursive);
            if (!hits.isEmpty()) {
                QStandardItem *it = model_->itemFromIndex(hits.front());
                it->removeRows(0, it->rowCount());
                it->appendRow(placeholder(code == 4 ? tr("(token required)") : tr("(error)")));
                it->setData(false, RemoteModel::LoadedRole);
            }
        }
    });
    job->go();
}

void RemoteBrowser::contextMenu(const QPoint &pos) {
    QStringList paths = selectedPaths();
    QMenu menu;
    if (!paths.isEmpty()) {
        menu.addAction(tr("Download"), this, [this, paths] { emit downloadRequested(paths); });
        menu.addAction(tr("Declare to MetaCat..."), this, [this, paths] { emit declareRequested(paths); });
        menu.addAction(tr("Copy URL"), this, [this, paths] {
            QStringList urls;
            for (const auto &p : paths) urls << QString::fromStdString(client_->location(p.toStdString()).url());
            QApplication::clipboard()->setText(urls.join('\n'));
        });
        menu.addSeparator();
        menu.addAction(style()->standardIcon(QStyle::SP_TrashIcon), tr("Delete..."), this, &RemoteBrowser::removeSelected);
        menu.addSeparator();
    }
    menu.addAction(tr("New folder..."), this, &RemoteBrowser::newFolder);
    menu.addAction(tr("Refresh"), this, &RemoteBrowser::refresh);
    menu.exec(view_->viewport()->mapToGlobal(pos));
}

void RemoteBrowser::newFolder() {
    QString dir = targetDirectory();
    bool ok = false;
    QString name = QInputDialog::getText(this, tr("New folder"), tr("Create in %1:").arg(dir), QLineEdit::Normal, {}, &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    QString path = address(nsPath(dir) + "/" + name.trimmed().toStdString());
    auto client = client_;
    auto *job = new Job([client, path](Job &) -> QVariant {
        client->mkdir(path.toStdString(), true);
        return path;
    });
    connect(job, &Job::finished, this, [this](const QVariant &v) {
        emit logLine(tr("created %1").arg(v.toString()));
        refresh();
    });
    connect(job, &Job::failed, this, [this](const QString &e) { QMessageBox::warning(this, tr("New folder"), e); });
    job->go();
}

void RemoteBrowser::removeSelected() {
    QStringList paths = selectedPaths();
    if (paths.isEmpty()) return;
    auto answer = QMessageBox::warning(this, tr("Delete"),
                                       tr("Permanently delete %n item(s) from FDP, including directory contents?\n\n%1",
                                          nullptr, int(paths.size()))
                                           .arg(paths.mid(0, 10).join('\n')),
                                       QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes) return;
    auto client = client_;
    auto *job = new Job([client, paths](Job &) -> QVariant {
        int n = 0;
        QStringList errors;
        for (const auto &p : paths) {
            auto r = client->remove(p.toStdString(), true, false);
            n += r.done();
            for (const auto &i : r.items)
                if (i.status == fdp::ItemStatus::Failed) errors << QString::fromStdString(i.source + ": " + i.error);
        }
        if (!errors.isEmpty()) throw fdp::Error(fdp::ErrorCode::Partial, errors.join('\n').toStdString());
        return n;
    });
    connect(job, &Job::finished, this, [this](const QVariant &v) {
        emit logLine(tr("deleted %1 item(s)").arg(v.toInt()));
        refresh();
    });
    connect(job, &Job::failed, this, [this](const QString &e) {
        QMessageBox::warning(this, tr("Delete"), e);
        refresh();
    });
    job->go();
}
