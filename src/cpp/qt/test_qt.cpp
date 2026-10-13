// test_qt.cpp - QtTest checks for the fdp-qt building blocks (offscreen).
#include "Job.hpp"
#include "JsonTree.hpp"
#include "TransferQueue.hpp"

#include <QSignalSpy>
#include <QtTest>

class FdpQtTest : public QObject {
    Q_OBJECT
private slots:
    void jobDeliversResultInGuiThread() {
        auto *job = new Job([](Job &j) -> QVariant {
            j.report("x", 10, 10, 1, 1);
            return 42;
        });
        QSignalSpy done(job, &Job::finished);
        QSignalSpy prog(job, &Job::progress);
        QThread *gui = QThread::currentThread();
        QThread *seen = nullptr;
        connect(job, &Job::finished, this, [&seen] { seen = QThread::currentThread(); });
        job->go();
        QVERIFY(done.wait(5000));
        QCOMPARE(done.front().front().toInt(), 42);
        QCOMPARE(prog.size(), 1);
        QTRY_COMPARE(seen, gui);   // queued delivery to the GUI thread
    }

    void jobReportsFailureWithCode() {
        auto *job = new Job([](Job &) -> QVariant { throw fdp::Error(fdp::ErrorCode::Auth, "no token"); });
        QSignalSpy failed(job, &Job::failed);
        job->go();
        QVERIFY(failed.wait(5000));
        QCOMPARE(failed.front().at(0).toString(), QString("no token"));
        QCOMPARE(failed.front().at(1).toInt(), 4);
    }

    void jobCancel() {
        std::atomic<bool> started{false};
        auto *job = new Job([&started](Job &j) -> QVariant {
            started = true;
            for (int i = 0; i < 500 && !j.cancelled(); ++i) QThread::msleep(10);
            return j.cancelled();
        });
        QSignalSpy done(job, &Job::finished);
        job->go();
        QTRY_VERIFY(started.load());
        job->cancel();
        QVERIFY(done.wait(5000));
        QVERIFY(done.front().front().toBool());
    }

    void jsonTree() {
        JsonTree t;
        t.setJson(R"({"name":"f.h5","size":12,"metadata":{"fn.path":"/amsc/x","fn.locations":["a","b"]}})");
        QCOMPARE(t.topLevelItemCount(), 3);
        QTreeWidgetItem *meta = t.findItems("metadata", Qt::MatchExactly).value(0);
        QVERIFY(meta);
        QCOMPARE(meta->childCount(), 2);
        t.setJson("not json");
        QVERIFY(t.topLevelItem(0)->text(0).startsWith("invalid JSON"));
    }

    void transferModel() {
        TransferModel m;
        TransferSpec s;
        s.sources = {"/amsc/public/a", "/amsc/public/b"};
        s.destination = "/tmp/";
        int id = m.add(s);
        QCOMPARE(m.rowCount(), 1);
        QCOMPARE(m.data(m.index(0, TransferModel::Source), Qt::DisplayRole).toString(), QString("2 items"));
        QCOMPARE(m.data(m.index(0, TransferModel::ProgressCol), Qt::UserRole).toInt(), -1);
        m.row(id)->state = TransferModel::State::Running;
        m.row(id)->done = 50;
        m.row(id)->total = 200;
        QCOMPARE(m.data(m.index(0, TransferModel::ProgressCol), Qt::UserRole).toInt(), 25);
        m.row(id)->state = TransferModel::State::Done;
        m.removeFinished();
        QCOMPARE(m.rowCount(), 0);
    }
};

QTEST_MAIN(FdpQtTest)
#include "test_qt.moc"
