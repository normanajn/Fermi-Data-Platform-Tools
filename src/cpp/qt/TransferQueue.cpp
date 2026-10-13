// TransferQueue.cpp - transfer queue model, progress delegate and job wiring.
#include "TransferQueue.hpp"

#include "Job.hpp"

#include <fdp/format.hpp>

#include <QApplication>
#include <QDateTime>
#include <QHeaderView>
#include <QMenu>
#include <QPainter>
#include <QRegularExpression>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStyledItemDelegate>

#include <map>
#include <mutex>

namespace {

class ProgressDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &opt, const QModelIndex &index) const override {
        int pct = index.data(Qt::UserRole).toInt();
        if (pct < 0) {
            QStyledItemDelegate::paint(p, opt, index);
            return;
        }
        QStyleOptionProgressBar bar;
        bar.rect = opt.rect.adjusted(2, 3, -2, -3);
        bar.minimum = 0;
        bar.maximum = 100;
        bar.progress = pct;
        bar.text = index.data(Qt::DisplayRole).toString();
        bar.textVisible = true;
        bar.state = opt.state | QStyle::State_Horizontal;
        QApplication::style()->drawControl(QStyle::CE_ProgressBar, &bar, p);
    }
};

QString state_text(TransferModel::State s) {
    switch (s) {
    case TransferModel::State::Queued: return QObject::tr("queued");
    case TransferModel::State::Running: return QObject::tr("running");
    case TransferModel::State::Done: return QObject::tr("done");
    case TransferModel::State::Failed: return QObject::tr("failed");
    case TransferModel::State::Cancelled: return QObject::tr("cancelled");
    }
    return {};
}

QString hs(qint64 b) { return QString::fromStdString(fdp::human_size(b)); }

}  // namespace

QVariant TransferModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid()) return {};
    const Row &r = rows_[size_t(index.row())];
    if (role == Qt::UserRole && index.column() == ProgressCol) {
        if (r.state == State::Queued) return -1;
        if (r.state == State::Done) return 100;
        return r.total > 0 ? int(100.0 * double(r.done) / double(r.total)) : 0;
    }
    if (role == Qt::ToolTipRole) {
        if (index.column() == Status && !r.message.isEmpty()) return r.message;
        if (index.column() == Source) return r.spec.sources.join('\n');
        if (index.column() == Destination) return r.spec.destination;
    }
    if (role == Qt::ForegroundRole && index.column() == Status) {
        if (r.state == State::Failed) return QColor(Qt::red);
        // Highlight transfers that skipped something ("2 skipped"), not "0 skipped".
        static const QRegularExpression skipped(QStringLiteral("\\b[1-9][0-9]* skipped"));
        if (r.state == State::Done && skipped.match(r.message).hasMatch()) return QColor(200, 120, 0);
    }
    if (role != Qt::DisplayRole) return {};
    switch (index.column()) {
    case Kind: return r.spec.kind == TransferSpec::Kind::Get ? tr("get") : tr("put");
    case Source: return r.spec.sources.size() == 1 ? r.spec.sources.front() : tr("%n items", nullptr, int(r.spec.sources.size()));
    case Destination: return r.spec.destination;
    case ProgressCol:
        if (r.file_count > 1) return tr("%1/%2 files").arg(r.file_index).arg(r.file_count);
        return r.total > 0 ? QStringLiteral("%1%").arg(int(100.0 * double(r.done) / double(r.total))) : QString();
    case Size: return r.total > 0 ? hs(r.total) : QString();
    case Rate: return r.state == State::Running && r.rate > 0 ? hs(qint64(r.rate)) + "/s" : QString();
    case Status: return r.message.isEmpty() ? state_text(r.state) : state_text(r.state) + ": " + r.message.section('\n', 0, 0);
    }
    return {};
}

QVariant TransferModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o != Qt::Horizontal || role != Qt::DisplayRole) return {};
    static const char *names[] = {"", "Source", "Destination", "Progress", "Size", "Rate", "Status"};
    return tr(names[section]);
}

int TransferModel::add(const TransferSpec &spec) {
    beginInsertRows({}, int(rows_.size()), int(rows_.size()));
    Row r;
    r.id = next_id_++;
    r.spec = spec;
    rows_.push_back(r);
    endInsertRows();
    return r.id;
}

TransferModel::Row *TransferModel::row(int id) {
    for (auto &r : rows_)
        if (r.id == id) return &r;
    return nullptr;
}

void TransferModel::changed(int id) {
    for (size_t i = 0; i < rows_.size(); ++i)
        if (rows_[i].id == id) emit dataChanged(index(int(i), 0), index(int(i), ColumnCount - 1));
}

void TransferModel::removeFinished() {
    for (int i = int(rows_.size()) - 1; i >= 0; --i) {
        State s = rows_[size_t(i)].state;
        if (s == State::Done || s == State::Failed || s == State::Cancelled) {
            beginRemoveRows({}, i, i);
            rows_.erase(rows_.begin() + i);
            endRemoveRows();
        }
    }
}

TransferQueue::TransferQueue(std::shared_ptr<fdp::Client> client, QWidget *parent)
    : QTableView(parent), client_(std::move(client)), model_(new TransferModel(this)) {
    setModel(model_);
    setItemDelegateForColumn(TransferModel::ProgressCol, new ProgressDelegate(this));
    setSelectionBehavior(SelectRows);
    setAlternatingRowColors(true);
    verticalHeader()->hide();
    horizontalHeader()->setStretchLastSection(true);
    horizontalHeader()->setSectionResizeMode(TransferModel::Source, QHeaderView::Interactive);
    setColumnWidth(TransferModel::Kind, 40);
    setColumnWidth(TransferModel::Source, 260);
    setColumnWidth(TransferModel::Destination, 260);
    setColumnWidth(TransferModel::ProgressCol, 140);
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QMenu menu;
        menu.addAction(tr("Cancel"), this, &TransferQueue::cancelSelected);
        menu.addAction(tr("Retry"), this, &TransferQueue::retrySelected);
        menu.addSeparator();
        menu.addAction(tr("Clear finished"), this, &TransferQueue::clearFinished);
        menu.exec(viewport()->mapToGlobal(pos));
    });
}

int TransferQueue::enqueue(const TransferSpec &spec) {
    int id = model_->add(spec);
    start(id);
    return id;
}

int TransferQueue::active() const {
    int n = 0;
    for (int i = 0; i < model_->rowCount(); ++i) {
        auto s = model_->at(i).state;
        n += s == TransferModel::State::Running || s == TransferModel::State::Queued;
    }
    return n;
}

void TransferQueue::start(int id) {
    TransferModel::Row *row = model_->row(id);
    if (!row) return;
    row->state = TransferModel::State::Queued;
    row->done = 0;
    row->message.clear();
    TransferSpec spec = row->spec;
    auto client = client_;
    auto *job = new Job([client, spec](Job &job) -> QVariant {
        fdp::TransferOptions o;
        o.recursive = spec.recursive;
        o.replace = spec.replace;
        o.skip_existing = spec.skip_existing;
        o.verify_checksum = client->config().verify_checksum;
        o.parallel = client->config().parallel;
        o.cancel = job.cancel_flag();
        // Several files may be in flight: report the sum over files.
        auto totals = std::make_shared<std::map<std::string, std::pair<qint64, qint64>>>();
        auto mutex = std::make_shared<std::mutex>();
        o.progress = [&job, totals, mutex](const fdp::Progress &p) {
            qint64 done = 0, total = 0;
            {
                std::lock_guard<std::mutex> lock(*mutex);
                (*totals)[p.source] = {p.bytes_done, p.bytes_total};
                for (const auto &kv : *totals) {
                    done += kv.second.first;
                    total += std::max<qint64>(0, kv.second.second);
                }
            }
            return job.report(QString::fromStdString(p.source), done, total, p.file_index, p.file_count);
        };
        std::vector<std::string> sources;
        for (const auto &s : spec.sources) sources.push_back(s.toStdString());
        fdp::TransferResult r = spec.kind == TransferSpec::Kind::Get
                                    ? client->get(sources, spec.destination.toStdString(), o)
                                    : client->put(sources, spec.destination.toStdString(), o);
        return QString::fromStdString(r.to_json());
    });
    row->job = job;
    connect(job, &Job::progress, this, [this, id](const QString &, qint64 done, qint64 total, int idx, int count) {
        auto *r = model_->row(id);
        if (!r) return;
        if (r->state != TransferModel::State::Running) {
            r->state = TransferModel::State::Running;
            r->started_ms = QDateTime::currentMSecsSinceEpoch();
        }
        r->done = done;
        r->total = total > 0 ? total : r->total;
        r->file_index = idx;
        r->file_count = count;
        double secs = double(QDateTime::currentMSecsSinceEpoch() - r->started_ms) / 1000.0;
        r->rate = secs > 0.5 ? double(done) / secs : 0;
        model_->changed(id);
    });
    connect(job, &Job::finished, this, [this, id](const QVariant &v) {
        auto *r = model_->row(id);
        if (!r) return;
        // Summarise the TransferResult JSON.
        QJsonObject o = QJsonDocument::fromJson(v.toString().toUtf8()).object();
        int done = o["done"].toInt(), failed = o["failed"].toInt(), skipped = o["skipped"].toInt();
        QStringList errors;
        for (const auto &it : o["items"].toArray()) {
            QJsonObject i = it.toObject();
            if (i["status"].toString() == "failed") errors << i["source"].toString() + ": " + i["error"].toString();
        }
        bool cancelled = r->job && r->job->cancelled();
        r->state = cancelled ? TransferModel::State::Cancelled
                             : failed ? TransferModel::State::Failed : TransferModel::State::Done;
        r->done = r->total > 0 ? r->total : r->done;
        QString summary = tr("%1 done, %2 skipped, %3 failed, %4").arg(done).arg(skipped).arg(failed)
                              .arg(hs(qint64(o["bytes"].toDouble())));
        r->message = errors.isEmpty() ? summary : errors.join('\n');
        model_->changed(id);
        for (const auto &e : errors) emit logLine(tr("transfer %1 failed: %2").arg(id).arg(e));
        emit transferFinished(id, failed == 0 && !cancelled, summary);
    });
    connect(job, &Job::failed, this, [this, id](const QString &err, int) {
        auto *r = model_->row(id);
        if (!r) return;
        r->state = TransferModel::State::Failed;
        r->message = err;
        model_->changed(id);
        emit logLine(tr("transfer %1 failed: %2").arg(id).arg(err));
        emit transferFinished(id, false, err);
    });
    model_->changed(id);
    job->go();
}

void TransferQueue::cancelSelected() {
    for (const auto &idx : selectionModel()->selectedRows()) {
        const auto &r = model_->at(idx.row());
        if (r.job) r.job->cancel();
    }
}

void TransferQueue::retrySelected() {
    for (const auto &idx : selectionModel()->selectedRows()) {
        const auto &r = model_->at(idx.row());
        if (r.state == TransferModel::State::Failed || r.state == TransferModel::State::Cancelled) start(r.id);
    }
}

void TransferQueue::clearFinished() { model_->removeFinished(); }
