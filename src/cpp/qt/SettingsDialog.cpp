// SettingsDialog.cpp - edit the main configuration keys and the roles map.
#include "SettingsDialog.hpp"

#include <fdp/config.hpp>
#include <fdp/error.hpp>

#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cstring>

namespace {
const char *kKeys[] = {
    "endpoints.webdav", "endpoints.xrootd", "endpoints.metacat", "endpoints.metacat_auth", "endpoints.amsc_data_api",
    "storage.base_path", "storage.public_path", "storage.default_protocol", "token.vault", "token.issuer",
    "token.htgettoken", "token.min_lifetime", "metacat.username", "transfer.parallel", "transfer.retries",
    "transfer.timeout", "transfer.verify_checksum", "transfer.ca_path", "transfer.ca_file",
};
}

SettingsDialog::SettingsDialog(const fdp::Config &config, QWidget *parent) : QDialog(parent), base_(config) {
    setWindowTitle(tr("Settings"));
    resize(700, 560);
    auto *layout = new QVBoxLayout(this);
    auto *tabs = new QTabWidget;
    auto *general = new QWidget;
    auto *form = new QFormLayout(general);
    for (const char *k : kKeys) {
        auto *e = new QLineEdit(QString::fromStdString(config.get(k)));
        fields_[k] = e;
        form->addRow(QString(k) + ":", e);
    }
    tabs->addTab(general, tr("General"));

    auto *rolesPage = new QWidget;
    auto *rl = new QVBoxLayout(rolesPage);
    auto *help = new QLabel(tr("Paths /amsc/<project>/... use the project's read role for reads and write role for "
                               "writes.  Unlisted projects use <project>read / <project>write.  Issuer is the "
                               "htgettoken -i name both roles belong to; empty uses token.issuer (now %1).  The same "
                               "role name under two issuers is two different tokens (amsc:novaread, nova:novaread).")
                                .arg(QString::fromStdString(config.issuer)));
    help->setWordWrap(true);
    rl->addWidget(help);
    roles_ = new QTableWidget(0, 4);
    roles_->setHorizontalHeaderLabels({tr("Project"), tr("Issuer"), tr("Read role"), tr("Write role")});
    roles_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    roles_->horizontalHeaderItem(1)->setToolTip(tr("htgettoken -i for this project's roles; empty: token.issuer"));
    for (const auto &[project, rs] : config.roles) {
        int r = roles_->rowCount();
        roles_->insertRow(r);
        roles_->setItem(r, 0, new QTableWidgetItem(QString::fromStdString(project)));
        roles_->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(rs.issuer)));
        roles_->setItem(r, 2, new QTableWidgetItem(QString::fromStdString(rs.read)));
        roles_->setItem(r, 3, new QTableWidgetItem(QString::fromStdString(rs.write)));
    }
    rl->addWidget(roles_, 1);
    auto *rb = new QHBoxLayout;
    auto *add = new QPushButton(tr("Add"));
    auto *del = new QPushButton(tr("Remove"));
    rb->addWidget(add);
    rb->addWidget(del);
    rb->addStretch();
    rl->addLayout(rb);
    connect(add, &QPushButton::clicked, this, [this] { roles_->insertRow(roles_->rowCount()); });
    connect(del, &QPushButton::clicked, this, [this] {
        if (roles_->currentRow() >= 0) roles_->removeRow(roles_->currentRow());
    });
    tabs->addTab(rolesPage, tr("Roles"));
    layout->addWidget(tabs, 1);

    auto *pl = new QHBoxLayout;
    // The YAML file in use, else the user configuration file; never a .env
    // file (which sources may also list).
    auto yaml = [](const std::string &s) {
        auto ends = [&](const char *x) { return s.size() >= std::strlen(x) && s.compare(s.size() - std::strlen(x), std::string::npos, x) == 0; };
        return ends(".yaml") || ends(".yml");
    };
    std::string where = fdp::user_config_dir() + "/fdp.yaml";
    for (const auto &s : config.sources)
        if (yaml(s)) where = s;
    path_ = new QLineEdit(QString::fromStdString(where));
    pl->addWidget(new QLabel(tr("Save to:")));
    pl->addWidget(path_, 1);
    layout->addLayout(pl);
    layout->addWidget(new QLabel(tr("Environment variables (FDP_*) and .env still override the saved file.")));

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        try {
            result();
            accept();
        } catch (const std::exception &e) {
            QMessageBox::warning(this, windowTitle(), QString::fromStdString(e.what()));
        }
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

fdp::Config SettingsDialog::result() const {
    fdp::Config c = base_;
    for (auto it = fields_.begin(); it != fields_.end(); ++it) c.set(it.key().toStdString(), it.value()->text().trimmed().toStdString());
    c.roles.clear();
    for (int r = 0; r < roles_->rowCount(); ++r) {
        auto text = [&](int col) { return roles_->item(r, col) ? roles_->item(r, col)->text().trimmed() : QString(); };
        if (text(0).isEmpty()) continue;
        // Through set(): rejects ':' in names (ISSUER:ROLE separator).
        std::string p = "roles." + text(0).toStdString() + ".";
        c.set(p + "issuer", text(1).toStdString());
        c.set(p + "read", text(2).toStdString());
        c.set(p + "write", text(3).toStdString());
    }
    return c;
}

fdp::Config SettingsDialog::fileResult(const std::string &path) const {
    fdp::Config c = fdp::Config::defaults();
    if (QFileInfo::exists(QString::fromStdString(path))) c.apply_yaml_file(path);
    for (auto it = fields_.begin(); it != fields_.end(); ++it) {
        std::string key = it.key().toStdString(), value = it.value()->text().trimmed().toStdString();
        if (value != base_.get(key)) c.set(key, value);   // edited in the dialog
    }
    fdp::Config edited = result();
    if (edited.roles != base_.roles) c.roles = edited.roles;
    return c;
}

QString SettingsDialog::savePath() const { return path_->text().trimmed(); }
