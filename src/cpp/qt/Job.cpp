// Job.cpp - background work on QThreadPool.
#include "Job.hpp"

#include <fdp/error.hpp>

#include <QDateTime>
#include <QThreadPool>

Job::Job(Fn fn, QObject *parent) : QObject(parent), fn_(std::move(fn)) { setAutoDelete(false); }

void Job::run() {
    try {
        QVariant r = fn_(*this);
        emit finished(r);
    } catch (const fdp::Error &e) {
        emit failed(QString::fromStdString(e.what()), static_cast<int>(e.code()));
    } catch (const std::exception &e) {
        emit failed(QString::fromStdString(e.what()), 1);
    }
    // Delete in the GUI thread after queued signals have been processed.
    deleteLater();
}

bool Job::report(const QString &item, qint64 done, qint64 total, int index, int count) {
    qint64 now = QDateTime::currentMSecsSinceEpoch();
    bool final = total > 0 && done >= total;
    if (final || now - last_ms_ >= 200) {
        last_ms_ = now;
        emit progress(item, done, total, index, count);
    }
    return !cancelled_;
}

void Job::go() { QThreadPool::globalInstance()->start(this); }
