// Job.hpp - background work on QThreadPool reporting to the GUI thread via signals.
#pragma once

#include <QObject>
#include <QRunnable>
#include <QString>
#include <QVariant>

#include <atomic>
#include <functional>

class Job : public QObject, public QRunnable {
    Q_OBJECT
public:
    using Fn = std::function<QVariant(Job &)>;
    explicit Job(Fn fn, QObject *parent = nullptr);

    void run() override;

    // Called from the worker thread; emits progress() (throttled to ~5 Hz
    // unless final).  Returns false when the job was cancelled.
    bool report(const QString &item, qint64 done, qint64 total, int index, int count);
    void log(const QString &line) { emit message(line); }

    void cancel() { cancelled_ = true; }
    bool cancelled() const { return cancelled_; }
    std::atomic<bool> *cancel_flag() { return &cancelled_; }

    // Usage:  auto *job = new Job(fn);  connect(job, ...);  job->go();
    // Connect before go() so no signal is missed.  The Job deletes itself
    // (in the GUI thread) after finished/failed has been delivered.
    void go();

signals:
    void progress(const QString &item, qint64 done, qint64 total, int index, int count);
    void message(const QString &line);
    void finished(const QVariant &result);
    void failed(const QString &error, int code);

private:
    Fn fn_;
    std::atomic<bool> cancelled_{false};
    std::atomic<qint64> last_ms_{0};   // report() runs on several OpenMP threads
};
