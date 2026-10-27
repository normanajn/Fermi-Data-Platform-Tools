// MetaCatBrowser.cpp - namespaces / datasets / files browser and MQL queries.
#include "MetaCatBrowser.hpp"

#include "JsonTree.hpp"
#include "Job.hpp"

#include <fdp/format.hpp>
#include <fdp/metacat.hpp>

#include <QCheckBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSplitter>
#include <QStandardItemModel>
#include <QTreeView>
#include <QVBoxLayout>

namespace {
enum Roles { KindRole = Qt::UserRole + 1, KeyRole, LoadedRole, RecordRole };
}

MetaCatBrowser::MetaCatBrowser(std::shared_ptr<fdp::Client> client, QWidget *parent)
    : QWidget(parent), client_(std::move(client)), model_(new QStandardItemModel(this)) {
    auto *layout = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    query_ = new QLineEdit;
    query_->setPlaceholderText(tr("MQL, e.g.  files from treasure:aoj where size > 2300000000 limit 20"));
    withMeta_ = new QCheckBox(tr("metadata"));
    auto *run = new QPushButton(tr("Run query"));
    auto *refresh = new QPushButton(tr("Reload"));
    top->addWidget(query_, 1);
    top->addWidget(withMeta_);
    top->addWidget(run);
    top->addWidget(refresh);
    layout->addLayout(top);

    auto *sess = new QHBoxLayout;
    session_ = new QLabel;
    auto *loginBtn = new QPushButton(tr("Log in"));
    auto *logoutBtn = new QPushButton(tr("Log out"));
    sess->addWidget(new QLabel(tr("MetaCat session:")));
    sess->addWidget(session_, 1);
    sess->addWidget(loginBtn);
    sess->addWidget(logoutBtn);
    layout->addLayout(sess);

    auto *split = new QSplitter;
    tree_ = new QTreeView;
    tree_->setModel(model_);
    tree_->setUniformRowHeights(true);
    tree_->setContextMenuPolicy(Qt::CustomContextMenu);
    model_->setHorizontalHeaderLabels({tr("Name"), tr("Files / size")});
    tree_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    details_ = new JsonTree;
    split->addWidget(tree_);
    split->addWidget(details_);
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 2);
    layout->addWidget(split, 1);

    connect(run, &QPushButton::clicked, this, &MetaCatBrowser::runQuery);
    connect(query_, &QLineEdit::returnPressed, this, &MetaCatBrowser::runQuery);
    connect(refresh, &QPushButton::clicked, this, &MetaCatBrowser::reload);
    connect(loginBtn, &QPushButton::clicked, this, &MetaCatBrowser::login);
    connect(logoutBtn, &QPushButton::clicked, this, &MetaCatBrowser::logout);
    connect(tree_, &QTreeView::expanded, this, [this](const QModelIndex &i) { expandItem(model_->itemFromIndex(i.siblingAtColumn(0))); });
    connect(tree_->selectionModel(), &QItemSelectionModel::currentChanged, this,
            [this](const QModelIndex &i) { showItem(model_->itemFromIndex(i.siblingAtColumn(0))); });
    connect(tree_, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QModelIndex i = tree_->indexAt(pos).siblingAtColumn(0);
        if (!i.isValid() || i.data(KindRole).toInt() != File) return;
        QJsonObject rec = i.data(RecordRole).toJsonObject();
        QString path = rec["metadata"].toObject()["fn.path"].toString();
        QMenu menu;
        QAction *show = menu.addAction(tr("Show in storage browser"));
        show->setEnabled(!path.isEmpty());
        if (menu.exec(tree_->viewport()->mapToGlobal(pos)) == show) emit openStoragePath(path.section('/', 0, -2));
    });
    updateSession();
}

void MetaCatBrowser::updateSession() {
    fdp::MetaCat mc(client_->config(), client_->tokens());
    auto s = mc.session();
    if (!s) session_->setText(tr("not logged in (reads are anonymous; declaring needs a session)"));
    else if (s->seconds_left() <= 0) session_->setText(tr("%1 - expired").arg(QString::fromStdString(s->user)));
    else session_->setText(tr("%1 - %2 left").arg(QString::fromStdString(s->user), QString::fromStdString(fdp::human_duration(s->seconds_left()))));
}

void MetaCatBrowser::login() {
    session_->setText(tr("logging in (htgettoken may open a browser) ..."));
    auto client = client_;
    auto *job = new Job([client](Job &) -> QVariant {
        fdp::MetaCat mc(client->config(), client->tokens());
        return QString::fromStdString(mc.login().user);
    });
    connect(job, &Job::finished, this, [this](const QVariant &v) {
        emit logLine(tr("logged in to MetaCat as %1").arg(v.toString()));
        updateSession();
    });
    connect(job, &Job::failed, this, [this](const QString &e) {
        emit logLine(tr("MetaCat login failed: %1").arg(e));
        updateSession();
    });
    job->go();
}

void MetaCatBrowser::logout() {
    fdp::MetaCat mc(client_->config(), client_->tokens());
    mc.logout();
    updateSession();
}

void MetaCatBrowser::reload() {
    model_->removeRows(0, model_->rowCount());
    const int gen = ++reloadGen_;   // only the latest reload fills the tree
    auto client = client_;
    auto *job = new Job([client](Job &) -> QVariant {
        fdp::MetaCat mc(client->config(), client->tokens());
        return QStringList{QString::fromStdString(mc.namespaces()), QString::fromStdString(mc.datasets())};
    });
    connect(job, &Job::finished, this, [this, gen](const QVariant &v) {
        if (gen != reloadGen_) return;
        QStringList parts = v.toStringList();
        QJsonArray nss = QJsonDocument::fromJson(parts[0].toUtf8()).array();
        QJsonArray dss = QJsonDocument::fromJson(parts[1].toUtf8()).array();
        QMap<QString, QStandardItem *> byName;
        for (const auto &n : nss) {
            QJsonObject o = n.toObject();
            auto *item = new QStandardItem(o["name"].toString());
            item->setData(Namespace, KindRole);
            item->setData(o, RecordRole);
            item->setEditable(false);
            byName[o["name"].toString()] = item;
            model_->appendRow({item, new QStandardItem});
        }
        for (const auto &d : dss) {
            QJsonObject o = d.toObject();
            QStandardItem *parent = byName.value(o["namespace"].toString());
            if (!parent) continue;
            auto *item = new QStandardItem(o["name"].toString());
            item->setData(Dataset, KindRole);
            item->setData(o["namespace"].toString() + ":" + o["name"].toString(), KeyRole);
            item->setData(o, RecordRole);
            item->setEditable(false);
            item->appendRow(new QStandardItem(tr("loading...")));
            auto *count = new QStandardItem(QString::number(o["file_count"].toInt()));
            count->setEditable(false);
            parent->appendRow({item, count});
        }
        for (auto *ns : byName) model_->setData(model_->indexFromItem(ns).siblingAtColumn(1), tr("%n dataset(s)", nullptr, ns->rowCount()));
        emit logLine(tr("MetaCat: %1 namespaces, %2 datasets").arg(nss.size()).arg(dss.size()));
    });
    connect(job, &Job::failed, this, [this](const QString &e) {
        details_->showMessage(e);
        emit logLine(tr("MetaCat: %1").arg(e));
    });
    job->go();
    updateSession();
}

void MetaCatBrowser::expandItem(QStandardItem *item) {
    if (!item || item->data(KindRole).toInt() != Dataset || item->data(LoadedRole).toBool()) return;
    item->setData(true, LoadedRole);
    QString did = item->data(KeyRole).toString();
    auto client = client_;
    auto *job = new Job([client, did](Job &) -> QVariant {
        fdp::MetaCat mc(client->config(), client->tokens());
        return QString::fromStdString(mc.dataset_files(did.toStdString(), true));
    });
    connect(job, &Job::finished, this, [this, did](const QVariant &v) {
        auto hits = model_->match(model_->index(0, 0), KeyRole, did, 1, Qt::MatchExactly | Qt::MatchRecursive);
        if (hits.isEmpty()) return;
        QStandardItem *ds = model_->itemFromIndex(hits.front());
        ds->removeRows(0, ds->rowCount());
        for (const auto &f : QJsonDocument::fromJson(v.toString().toUtf8()).array()) {
            QJsonObject o = f.toObject();
            auto *item = new QStandardItem(o["name"].toString());
            item->setData(File, KindRole);
            item->setData(o["namespace"].toString() + ":" + o["name"].toString(), KeyRole);
            item->setData(o, RecordRole);
            item->setEditable(false);
            auto *size = new QStandardItem(QString::fromStdString(fdp::human_size(qint64(o["size"].toDouble()))));
            size->setEditable(false);
            ds->appendRow({item, size});
        }
    });
    connect(job, &Job::failed, this, [this](const QString &e) { emit logLine(e); });
    job->go();
}

void MetaCatBrowser::showItem(QStandardItem *item) {
    if (!item) return;
    details_->setValue(item->data(RecordRole).toJsonObject());
}

void MetaCatBrowser::runQuery() {
    QString mql = query_->text().trimmed();
    if (mql.isEmpty()) return;
    bool meta = withMeta_->isChecked();
    auto client = client_;
    details_->showMessage(tr("running query ..."));
    auto *job = new Job([client, mql, meta](Job &) -> QVariant {
        fdp::MetaCat mc(client->config(), client->tokens());
        return QString::fromStdString(mc.query(mql.toStdString(), meta));
    });
    connect(job, &Job::finished, this, [this, mql](const QVariant &v) {
        QJsonArray arr = QJsonDocument::fromJson(v.toString().toUtf8()).array();
        auto *root = new QStandardItem(tr("Query: %1").arg(mql));
        root->setData(QueryRoot, KindRole);
        root->setEditable(false);
        for (const auto &f : arr) {
            QJsonObject o = f.toObject();
            auto *item = new QStandardItem(o["namespace"].toString() + ":" + o["name"].toString());
            item->setData(File, KindRole);
            item->setData(o, RecordRole);
            item->setEditable(false);
            auto *size = new QStandardItem(QString::fromStdString(fdp::human_size(qint64(o["size"].toDouble()))));
            size->setEditable(false);
            root->appendRow({item, size});
        }
        auto *count = new QStandardItem(tr("%n file(s)", nullptr, int(arr.size())));
        count->setEditable(false);
        model_->insertRow(0, {root, count});
        tree_->expand(root->index());
        details_->setValue(arr);
    });
    connect(job, &Job::failed, this, [this](const QString &e) { details_->showMessage(e); });
    job->go();
}
