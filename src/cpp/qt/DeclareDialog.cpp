// DeclareDialog.cpp - generate, validate and declare MetaCat metadata for FDP files.
#include "DeclareDialog.hpp"

#include "JsonTree.hpp"
#include "Job.hpp"

#include <fdp/metacat.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QSplitter>
#include <QVBoxLayout>

DeclareDialog::DeclareDialog(std::shared_ptr<fdp::Client> client, const QStringList &remotePaths, QWidget *parent)
    : QDialog(parent), client_(std::move(client)), paths_(remotePaths) {
    setWindowTitle(tr("Declare to MetaCat"));
    resize(900, 700);
    auto *layout = new QVBoxLayout(this);
    auto *src = new QLabel(tr("<b>Source:</b> %1").arg(paths_.join(", ").toHtmlEscaped()));
    src->setWordWrap(true);
    layout->addWidget(src);

    auto *box = new QGroupBox(tr("Declaration"));
    auto *form = new QFormLayout(box);
    QString first = paths_.value(0);
    QString project = QString::fromStdString(client_->tokens().project_of(first.toStdString()));
    namespace_ = new QLineEdit(project);
    dataset_ = new QLineEdit(first.section('/', -1));
    description_ = new QLineEdit;
    description_->setPlaceholderText(tr("default: This is a file from the <dataset> dataset"));
    dsDescription_ = new QLineEdit;
    extension_ = new QLineEdit;
    extension_->setPlaceholderText(tr("e.g. .h5 (empty: all files)"));
    nsubdirs_ = new QSpinBox;
    nsubdirs_->setRange(0, 20);
    badNames_ = new QComboBox;
    badNames_->addItems({tr("abort"), tr("ignore"), tr("fix")});
    sha256_ = new QCheckBox(tr("compute sha256 (reads every file)"));
    sha256_->setChecked(true);
    ownerRole_ = new QLineEdit;
    ownerRole_->setPlaceholderText(tr("owner role for a new namespace, e.g. %1_write").arg(project));
    dryRun_ = new QCheckBox(tr("dry run (MetaCat validates, nothing is stored)"));
    form->addRow(tr("Namespace:"), namespace_);
    form->addRow(tr("Dataset:"), dataset_);
    form->addRow(tr("File description:"), description_);
    form->addRow(tr("Dataset description:"), dsDescription_);
    form->addRow(tr("Extension:"), extension_);
    form->addRow(tr("Directories in names:"), nsubdirs_);
    form->addRow(tr("Invalid names:"), badNames_);
    form->addRow(QString(), sha256_);
    form->addRow(tr("Owner role:"), ownerRole_);
    form->addRow(QString(), dryRun_);
    layout->addWidget(box);

    auto *split = new QSplitter(Qt::Vertical);
    problems_ = new QListWidget;
    preview_ = new JsonTree;
    split->addWidget(problems_);
    split->addWidget(preview_);
    split->setStretchFactor(1, 3);
    layout->addWidget(split, 1);
    status_ = new QLabel;
    layout->addWidget(status_);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    generateBtn_ = buttons->addButton(tr("Generate"), QDialogButtonBox::ActionRole);
    declareBtn_ = buttons->addButton(tr("Declare"), QDialogButtonBox::AcceptRole);
    declareBtn_->setEnabled(false);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(generateBtn_, &QPushButton::clicked, this, &DeclareDialog::generate);
    disconnect(buttons, &QDialogButtonBox::accepted, nullptr, nullptr);
    connect(declareBtn_, &QPushButton::clicked, this, &DeclareDialog::declare);
    connect(namespace_, &QLineEdit::textChanged, this, &DeclareDialog::validate);
}

void DeclareDialog::setBusy(bool busy, const QString &what) {
    generateBtn_->setEnabled(!busy);
    declareBtn_->setEnabled(!busy && !files_.isEmpty());
    status_->setText(what);
}

void DeclareDialog::generate() {
    if (namespace_->text().isEmpty() || dataset_->text().isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Namespace and dataset are required."));
        return;
    }
    fdp::amsc::GenerateOptions g;
    g.namespace_name = namespace_->text().toStdString();
    g.dataset = dataset_->text().toStdString();
    g.description = description_->text().toStdString();
    g.extension = extension_->text().toStdString();
    g.nsubdirs = nsubdirs_->value();
    g.bad_names = badNames_->currentIndex() == 2   ? fdp::amsc::BadNames::Fix
                  : badNames_->currentIndex() == 1 ? fdp::amsc::BadNames::Ignore
                                                   : fdp::amsc::BadNames::Abort;
    g.sha256 = sha256_->isChecked();
    auto client = client_;
    QStringList paths = paths_;
    setBusy(true, tr("Generating metadata (listing%1) ...").arg(g.sha256 ? tr(" and reading files for sha256") : QString()));
    auto *job = new Job([client, paths, g](Job &job) mutable -> QVariant {
        QJsonArray all;
        QStringList notes;
        for (const auto &p : paths) {
            fdp::Entry e = client->stat(p.toStdString());
            std::string dir = e.is_dir() ? e.path : e.path.substr(0, e.path.find_last_of('/'));
            fdp::amsc::GenerateOptions opt = g;
            opt.progress = [&job](const std::string &f, int i, int n) {
                return job.report(QString::fromStdString(f), i, n, i, n);
            };
            if (!e.is_dir()) opt.recursive = false;
            auto r = fdp::amsc::generate_remote(*client, dir, opt);
            if (!r.bad.empty()) {
                QStringList bad;
                for (const auto &b : r.bad) bad << QString::fromStdString(b);
                throw fdp::Error(fdp::ErrorCode::Usage, ("invalid file names (choose ignore or fix):\n" + bad.join('\n')).toStdString());
            }
            for (const auto &s : r.skipped) notes << QObject::tr("skipped: %1").arg(QString::fromStdString(s));
            for (const auto &s : r.renamed) notes << QObject::tr("renamed: %1").arg(QString::fromStdString(s));
            for (const auto &f : QJsonDocument::fromJson(QByteArray::fromStdString(r.files_json)).array()) {
                QJsonObject o = f.toObject();
                // A file selection keeps only the selected files from its directory.
                if (!e.is_dir() && o["metadata"].toObject()["fn.path"].toString() != p) continue;
                all.append(o);
            }
        }
        return QVariantList{QJsonDocument(all).toJson(QJsonDocument::Compact), notes};
    });
    connect(job, &Job::progress, this, [this](const QString &item, qint64 done, qint64 total) {
        status_->setText(tr("[%1/%2] %3").arg(done).arg(total).arg(item.section('/', -1)));
    });
    connect(job, &Job::finished, this, [this](const QVariant &v) {
        QVariantList l = v.toList();
        files_ = QJsonDocument::fromJson(l[0].toByteArray()).array();
        preview_->setValue(files_);
        setBusy(false, tr("%n file record(s) generated", nullptr, int(files_.size())));
        validate();
        for (const auto &n : l[1].toStringList()) problems_->addItem(n);
    });
    connect(job, &Job::failed, this, [this](const QString &e) {
        setBusy(false, tr("generation failed"));
        QMessageBox::warning(this, windowTitle(), e);
    });
    job->go();
}

void DeclareDialog::validate() {
    problems_->clear();
    if (files_.isEmpty()) return;
    auto probs = fdp::amsc::validate(namespace_->text().toStdString(),
                                     QJsonDocument(files_).toJson(QJsonDocument::Compact).toStdString());
    int fatal = 0;
    for (const auto &p : probs) {
        auto *item = new QListWidgetItem(QString::fromStdString((p.fatal ? "error: " : "warning: ") + p.item + ": " + p.message));
        item->setForeground(p.fatal ? Qt::red : QColor(200, 120, 0));
        problems_->addItem(item);
        fatal += p.fatal;
    }
    if (probs.empty()) problems_->addItem(tr("validation: ok"));
    declareBtn_->setEnabled(fatal == 0 && !files_.isEmpty());
}

void DeclareDialog::declare() {
    fdp::MetaCat probe(client_->config(), client_->tokens());
    auto s = probe.session();
    if (!s || s->seconds_left() <= 0) {
        QMessageBox::information(this, windowTitle(),
                                 tr("Declaring needs a MetaCat session. Use \"Log in\" on the MetaCat tab first."));
        return;
    }
    QString ns = namespace_->text(), ds = dataset_->text(), dsdesc = dsDescription_->text(), owner = ownerRole_->text();
    bool dry = dryRun_->isChecked();
    QString filesJson = QString::fromUtf8(QJsonDocument(files_).toJson(QJsonDocument::Compact));
    QString firstDir = files_.first().toObject()["metadata"].toObject()["fn.path"].toString().section('/', 0, -2);
    auto client = client_;
    setBusy(true, tr("Declaring ..."));
    auto *job = new Job([=](Job &job) -> QVariant {
        fdp::MetaCat mc(client->config(), client->tokens());
        std::string did = (ns + ":" + ds).toStdString();
        try {
            mc.get_namespace(ns.toStdString());
        } catch (const fdp::Error &e) {
            if (e.code() != fdp::ErrorCode::NotFound) throw;
            if (!dry) mc.create_namespace(ns.toStdString(), owner.toStdString());
            job.log(QObject::tr("created namespace %1").arg(ns));
        }
        try {
            mc.dataset(did);
        } catch (const fdp::Error &e) {
            if (e.code() != fdp::ErrorCode::NotFound) throw;
            if (!dry) {
                mc.create_dataset(did, fdp::amsc::dataset_metadata(client->config(), ds.toStdString(), dsdesc.toStdString(),
                                                                   firstDir.toStdString()),
                                  dsdesc.toStdString());
                job.log(QObject::tr("created dataset %1").arg(QString::fromStdString(did)));
            } else {
                return QObject::tr("dry run: dataset %1 does not exist yet; it would be created").arg(QString::fromStdString(did));
            }
        }
        std::string out = mc.declare_files(did, filesJson.toStdString(), dry);
        int n = int(QJsonDocument::fromJson(QByteArray::fromStdString(out)).array().size());
        return (dry ? QObject::tr("dry run ok: %1 file(s) would be declared into %2")
                    : QObject::tr("declared %1 file(s) into %2"))
            .arg(n)
            .arg(QString::fromStdString(did));
    });
    connect(job, &Job::message, this, &DeclareDialog::logLine);
    connect(job, &Job::finished, this, [this](const QVariant &v) {
        setBusy(false, v.toString());
        emit logLine(v.toString());
        QMessageBox::information(this, windowTitle(), v.toString());
    });
    connect(job, &Job::failed, this, [this](const QString &e) {
        setBusy(false, tr("declaration failed"));
        emit logLine(tr("declare failed: %1").arg(e));
        QMessageBox::warning(this, windowTitle(), e);
    });
    job->go();
}
