// MetadataPanel.cpp - storage details and MetaCat record of the selected FDP entry.
#include "MetadataPanel.hpp"

#include "JsonTree.hpp"
#include "Job.hpp"

#include <fdp/format.hpp>
#include <fdp/metacat.hpp>

#include <QDateTime>
#include <QFormLayout>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QVBoxLayout>

MetadataPanel::MetadataPanel(std::shared_ptr<fdp::Client> client, QWidget *parent)
    : QWidget(parent), client_(std::move(client)) {
    auto *layout = new QVBoxLayout(this);
    auto *box = new QGroupBox(tr("Storage"));
    auto *form = new QFormLayout(box);
    auto mk = [](QLabel *&l) {
        l = new QLabel;
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
        l->setWordWrap(true);
        return l;
    };
    form->addRow(tr("Path:"), mk(path_));
    form->addRow(tr("Size:"), mk(size_));
    form->addRow(tr("Modified:"), mk(mtime_));
    form->addRow(tr("adler32:"), mk(checksum_));
    form->addRow(tr("URL:"), mk(url_));
    form->addRow(tr("Roles:"), mk(role_));
    form->addRow(tr("MetaCat:"), mk(did_));
    layout->addWidget(box);
    tree_ = new JsonTree;
    layout->addWidget(tree_, 1);
    tree_->showMessage(tr("Select a file to see its MetaCat metadata"));
}

void MetadataPanel::showEntry(const QJsonObject &e) {
    QString path = e["path"].toString();
    current_ = path;
    bool dir = e["type"].toString() == "dir";
    path_->setText(path);
    qint64 size = qint64(e["size"].toDouble());
    size_->setText(dir ? tr("directory") : QStringLiteral("%1 (%2 bytes)").arg(QString::fromStdString(fdp::human_size(size))).arg(size));
    qint64 mt = qint64(e["mtime"].toDouble());
    mtime_->setText(mt ? QDateTime::fromSecsSinceEpoch(mt).toUTC().toString(Qt::ISODate) : QString());
    checksum_->setText(e["checksums"].toObject()["adler32"].toString());
    try {
        url_->setText(QString::fromStdString(client_->location(path.toStdString()).url()));
        auto &tm = client_->tokens();
        auto rr = tm.spec_for(path.toStdString(), fdp::Access::Read);
        auto rw = tm.spec_for(path.toStdString(), fdp::Access::Write);
        role_->setText(tr("read: %1, write: %2").arg(rr.role.empty() ? tr("(public)") : QString::fromStdString(rr.str()),
                                                      QString::fromStdString(rw.str())));
    } catch (const std::exception &ex) {
        role_->setText(QString::fromStdString(ex.what()));
    }
    did_->setText(dir ? tr("(directories are not catalogued)") : tr("looking up..."));
    if (dir) {
        tree_->showMessage(tr("Directory: select a file"));
        return;
    }
    tree_->showMessage(tr("Querying MetaCat for %1 ...").arg(path));
    auto client = client_;
    auto *job = new Job([client, path](Job &) -> QVariant {
        fdp::MetaCat mc(client->config(), client->tokens());
        return QString::fromStdString(mc.find_by_path(path.toStdString()));
    });
    connect(job, &Job::finished, this, [this, path](const QVariant &v) {
        if (path != current_) return;   // stale
        QJsonArray arr = QJsonDocument::fromJson(v.toString().toUtf8()).array();
        if (arr.isEmpty()) {
            did_->setText(tr("not declared"));
            tree_->showMessage(tr("No MetaCat record has fn.path = %1").arg(path));
            return;
        }
        QJsonObject f = arr.first().toObject();
        did_->setText(f["namespace"].toString() + ":" + f["name"].toString() +
                      (arr.size() > 1 ? tr("  (+%1 more)").arg(arr.size() - 1) : QString()));
        tree_->setValue(arr.size() == 1 ? QJsonValue(f) : QJsonValue(arr));
    });
    connect(job, &Job::failed, this, [this, path](const QString &err) {
        if (path != current_) return;
        did_->setText(tr("lookup failed"));
        tree_->showMessage(err);
        emit logLine(tr("MetaCat lookup for %1 failed: %2").arg(path, err));
    });
    job->go();
}
