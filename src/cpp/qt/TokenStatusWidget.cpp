// TokenStatusWidget.cpp - role selector with token expiry and "Get token".
#include "TokenStatusWidget.hpp"

#include "Job.hpp"

#include <fdp/format.hpp>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSet>
#include <QTimer>

TokenStatusWidget::TokenStatusWidget(std::shared_ptr<fdp::Client> client, QWidget *parent)
    : QWidget(parent), client_(std::move(client)) {
    auto *l = new QHBoxLayout(this);
    l->setContentsMargins(4, 0, 4, 0);
    roles_ = new QComboBox;
    roles_->setToolTip(tr("Vault role (htgettoken -r).  The role used for each path comes from the roles map."));
    state_ = new QLabel;
    get_ = new QPushButton(tr("Get token"));
    get_->setToolTip(tr("Run htgettoken for the selected role (a browser login may be needed the first time)"));
    l->addWidget(new QLabel(tr("Role:")));
    l->addWidget(roles_);
    l->addWidget(state_);
    l->addWidget(get_);
    connect(roles_, &QComboBox::currentTextChanged, this, &TokenStatusWidget::refresh);
    connect(get_, &QPushButton::clicked, this, [this] { fetch(); });
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &TokenStatusWidget::refresh);
    timer->start(30000);
    reloadRoles();
}

void TokenStatusWidget::reloadRoles() {
    QString keep = roles_->currentText();
    roles_->clear();
    QSet<QString> seen;
    const auto &cfg = client_->config();
    for (const auto &[project, rs0] : cfg.roles) {
        auto rs = cfg.roles_for(project);
        for (const auto &r : {rs.read, rs.write}) {
            QString q = QString::fromStdString(r);
            if (!seen.contains(q)) {
                seen.insert(q);
                roles_->addItem(q);
            }
        }
    }
    int i = roles_->findText(keep);
    if (i >= 0) roles_->setCurrentIndex(i);
    refresh();
}

void TokenStatusWidget::followPath(const QString &path) {
    try {
        std::string role = client_->tokens().role_for(client_->location(path.toStdString()).path, fdp::Access::Read);
        int i = role.empty() ? -1 : roles_->findText(QString::fromStdString(role));
        if (i >= 0) roles_->setCurrentIndex(i);
    } catch (const std::exception &) {
    }
}

void TokenStatusWidget::refresh() {
    QString role = roles_->currentText();
    if (role.isEmpty()) return;
    auto &tm = client_->tokens();
    auto t = tm.cached(tm.spec(role.toStdString()));
    if (!t) {
        state_->setText(tr("<span style='color:gray'>no token</span>"));
    } else if (t->expired()) {
        state_->setText(tr("<span style='color:red'>expired</span>"));
    } else {
        QString color = t->seconds_left() < 600 ? "orange" : "green";
        state_->setText(QStringLiteral("<span style='color:%1'>%2 left</span>")
                            .arg(color, QString::fromStdString(fdp::human_duration(t->seconds_left()))));
    }
    if (t) {
        QStringList scopes;
        for (const auto &s : t->scopes) scopes << QString::fromStdString(s);
        state_->setToolTip(tr("subject %1\nscopes: %2\nfile: %3")
                               .arg(QString::fromStdString(t->subject), scopes.join(' '), QString::fromStdString(t->source)));
    }
}

void TokenStatusWidget::fetch(const QString &roleIn) {
    QString role = roleIn.isEmpty() ? roles_->currentText() : roleIn;
    get_->setEnabled(false);
    state_->setText(tr("running htgettoken ..."));
    auto client = client_;
    // htgettoken output (device URL, prompts) reaches the GUI through the
    // TokenManager output callback installed by MainWindow.
    auto *job = new Job([client, role](Job &) -> QVariant {
        auto &tm = client->tokens();
        auto t = tm.get(tm.spec(role.toStdString()), true, false, true);
        return QString::fromStdString(fdp::human_duration(t.seconds_left()));
    });
    connect(job, &Job::finished, this, [this, role](const QVariant &v) {
        get_->setEnabled(true);
        emit logLine(tr("token for %1: %2 left").arg(role, v.toString()));
        refresh();
    });
    connect(job, &Job::failed, this, [this, role](const QString &e) {
        get_->setEnabled(true);
        emit logLine(tr("token for %1 failed: %2").arg(role, e));
        refresh();
    });
    job->go();
}
