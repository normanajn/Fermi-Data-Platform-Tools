// TokenStatusWidget.cpp - role selector with token expiry and "Get token".
#include "TokenStatusWidget.hpp"

#include "Job.hpp"

#include <fdp/format.hpp>

#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMap>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QTimer>

TokenStatusWidget::TokenStatusWidget(std::shared_ptr<fdp::Client> client, QWidget *parent)
    : QWidget(parent), client_(std::move(client)) {
    auto *l = new QHBoxLayout(this);
    l->setContentsMargins(4, 0, 4, 0);
    roles_ = new QComboBox;
    roles_->setToolTip(tr("Token as ISSUER:ROLE (htgettoken -i ISSUER -r ROLE).  The same role name under two "
                          "issuers is two different tokens.  The token used for each path comes from the roles map."));
    state_ = new QLabel;
    get_ = new QPushButton(tr("Get token"));
    get_->setToolTip(tr("Run htgettoken for the selected role (a browser login may be needed the first time)"));
    l->addWidget(new QLabel(tr("Token:")));
    l->addWidget(roles_);
    l->addWidget(state_);
    renew_ = new QPushButton(tr("Renew"));
    renew_->setToolTip(tr("Fetch a newly issued token with the full lifetime for the selected role, even if the current one is valid"));
    rescan_ = new QPushButton(tr("Rescan"));
    rescan_->setToolTip(tr("Look for token files again (tokens from htgettoken runs in a terminal appear here)"));
    l->addWidget(get_);
    l->addWidget(renew_);
    l->addWidget(rescan_);
    connect(roles_, &QComboBox::currentTextChanged, this, &TokenStatusWidget::refresh);
    connect(get_, &QPushButton::clicked, this, [this] { fetch(); });
    connect(renew_, &QPushButton::clicked, this, [this] { fetch({}, true); });
    connect(rescan_, &QPushButton::clicked, this, &TokenStatusWidget::reloadRoles);
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &TokenStatusWidget::reloadRoles);
    timer->start(15000);
    reloadRoles();
}

void TokenStatusWidget::reloadRoles() {
    QString keep = roles_->currentText();
    // ISSUER:ROLE -> what uses it, for the item tooltips.
    QMap<QString, QStringList> uses;
    const auto &cfg = client_->config();
    for (const auto &[project, rs0] : cfg.roles) {
        auto rs = cfg.roles_for(project);
        QString p = QString::fromStdString(project);
        uses[QString::fromStdString(rs.issuer + ":" + rs.read)] << tr("%1 read").arg(p);
        uses[QString::fromStdString(rs.issuer + ":" + rs.write)] << tr("%1 write").arg(p);
    }
    // Directory scan of a few small files; cheap enough for the GUI thread.
    for (const auto &t : client_->tokens().discover())
        if (!t.role.empty()) uses[QString::fromStdString(t.ref())];   // tokens outside the map too
    QStringList list = uses.keys();   // QMap: sorted
    QStringList current;
    for (int i = 0; i < roles_->count(); ++i) current << roles_->itemText(i);
    if (current != list) {
        QSignalBlocker block(roles_);
        roles_->clear();
        for (const auto &ref : list) {
            roles_->addItem(ref);
            int colon = ref.indexOf(':');
            QString tip = colon < 0 ? tr("role %1, issuer unknown (resolved through the roles map)").arg(ref)
                                    : tr("issuer %1, role %2  (htgettoken -i %1 -r %2)").arg(ref.left(colon), ref.mid(colon + 1));
            tip += "\n" + (uses[ref].isEmpty() ? tr("not in the roles map (token found on disk)")
                                               : tr("roles map: %1").arg(uses[ref].join(", ")));
            roles_->setItemData(roles_->count() - 1, tip, Qt::ToolTipRole);
        }
        int i = roles_->findText(keep);
        roles_->setCurrentIndex(i >= 0 ? i : 0);
    }
    refresh();
}

void TokenStatusWidget::followPath(const QString &path) {
    try {
        auto &tm = client_->tokens();
        std::string p = client_->location(path.toStdString()).path;
        // The token a read would actually use (roles map, or a scope match
        // among the tokens on disk of the same issuer).
        auto ch = tm.choose(p, fdp::Access::Read);
        std::string ref = ch.token && !ch.token->role.empty() && ch.reason != "override" ? ch.token->ref() : ch.ref();
        int i = ref.empty() ? -1 : roles_->findText(QString::fromStdString(ref));
        if (i >= 0) roles_->setCurrentIndex(i);
    } catch (const std::exception &) {
    }
}

void TokenStatusWidget::refresh() {
    QString role = roles_->currentText();
    if (role.isEmpty()) return;
    auto &tm = client_->tokens();
    std::optional<fdp::TokenInfo> t;
    try {
        t = tm.cached(tm.spec(role.toStdString()));
    } catch (const std::exception &e) {   // bare role listed under several issuers
        state_->setText(QStringLiteral("<span style='color:red'>%1</span>").arg(QString::fromStdString(e.what()).toHtmlEscaped()));
        return;
    }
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
        state_->setToolTip(tr("issuer %1 (iss %2)\nsubject %3\nscopes: %4\nfile: %5")
                               .arg(QString::fromStdString(t->issuer_alias), QString::fromStdString(t->issuer),
                                    QString::fromStdString(t->subject), scopes.join(' '), QString::fromStdString(t->source)));
    }
}

void TokenStatusWidget::fetch(const QString &roleIn, bool force) {
    QString role = roleIn.isEmpty() ? roles_->currentText() : roleIn;
    get_->setEnabled(false);
    renew_->setEnabled(false);
    state_->setText(tr("running htgettoken ..."));
    auto client = client_;
    // htgettoken output (device URL, prompts) reaches the GUI through the
    // TokenManager output callback installed by MainWindow.
    auto *job = new Job([client, role, force](Job &) -> QVariant {
        auto &tm = client->tokens();
        auto t = tm.get(tm.spec(role.toStdString()), true, force, true);
        return QString::fromStdString(fdp::human_duration(t.seconds_left()));
    });
    connect(job, &Job::finished, this, [this, role](const QVariant &v) {
        get_->setEnabled(true);
        renew_->setEnabled(true);
        emit logLine(tr("token for %1: %2 left").arg(role, v.toString()));
        refresh();
    });
    connect(job, &Job::failed, this, [this, role](const QString &e) {
        get_->setEnabled(true);
        renew_->setEnabled(true);
        emit logLine(tr("token for %1 failed: %2").arg(role, e));
        refresh();
    });
    job->go();
}
