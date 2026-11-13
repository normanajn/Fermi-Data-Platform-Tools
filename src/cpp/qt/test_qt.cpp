// test_qt.cpp - QtTest checks for the fdp-qt building blocks (offscreen).
#include "Job.hpp"
#include "JsonTree.hpp"
#include "RemoteBrowser.hpp"
#include "SettingsDialog.hpp"
#include "TransferQueue.hpp"

#include <QDir>
#include <QFile>
#include <QItemSelectionModel>
#include <QLineEdit>
#include <QProcess>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTreeView>
#include <QtTest>

namespace {

quint16 freePort() {
    QTcpServer s;
    s.listen(QHostAddress::LocalHost, 0);
    return s.serverPort();   // closed again when s goes out of scope
}

}  // namespace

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

    // Review M10: Settings -> Save writes the YAML file's own values plus the
    // edits, not the merged configuration (FDP_*, .env and --set overrides).
    void settingsSaveWritesOnlyEdits() {
        QTemporaryDir dir;
        const std::string path = (dir.path() + "/fdp.yaml").toStdString();
        {
            QFile f(QString::fromStdString(path));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("transfer:\n  parallel: 6\n");
        }
        fdp::Config cfg = fdp::Config::load(path, "/dev/null");
        cfg.set("endpoints.webdav", "https://override.example:2880");   // as if from FDP_ENDPOINTS_WEBDAV
        SettingsDialog dlg(cfg);
        QCOMPARE(dlg.savePath(), QString::fromStdString(path));
        QLineEdit *parallel = nullptr;
        for (auto *e : dlg.findChildren<QLineEdit *>())
            if (e->text() == "6") parallel = e;
        QVERIFY(parallel);
        parallel->setText("8");
        fdp::Config out = dlg.fileResult(path);
        QCOMPARE(out.parallel, 8);                                         // edited
        QCOMPARE(out.webdav_url, fdp::Config::defaults().webdav_url);      // override not saved
        QCOMPARE(dlg.result().webdav_url, std::string("https://override.example:2880"));   // still used this session
    }

    // The roles table has an Issuer column: shown as configured (empty =
    // token.issuer), edited, and saved as roles.<project>.issuer.
    void settingsRolesIssuerColumn() {
        fdp::Config cfg = fdp::Config::defaults();
        cfg.set("roles.nova.issuer", "amsc");
        SettingsDialog dlg(cfg);
        auto *table = dlg.findChild<QTableWidget *>();
        QVERIFY(table);
        QCOMPARE(table->columnCount(), 4);
        QCOMPARE(table->horizontalHeaderItem(1)->text(), QString("Issuer"));
        int nova = -1, dune = -1;
        for (int r = 0; r < table->rowCount(); ++r) {
            if (table->item(r, 0)->text() == "nova") nova = r;
            if (table->item(r, 0)->text() == "dune") dune = r;
        }
        QVERIFY(nova >= 0 && dune >= 0);
        QCOMPARE(table->item(nova, 1)->text(), QString("amsc"));
        QCOMPARE(table->item(dune, 1)->text(), QString(""));
        table->item(dune, 1)->setText("dune");
        fdp::Config out = dlg.result();
        QCOMPARE(out.roles_for("dune").issuer, std::string("dune"));
        QCOMPARE(out.roles_for("nova").issuer, std::string("amsc"));
        QCOMPARE(out.roles_for("nova").read, std::string("novaread"));
        table->item(dune, 1)->setText("bad:name");
        QVERIFY_THROWS_EXCEPTION(fdp::Error, dlg.result());
    }

    // Issue #4: an explicit URL keeps its server and protocol for the listing
    // and for every path the browser hands out; the configured endpoint
    // (a closed port here) is never used for it.
    void remoteBrowserKeepsExplicitEndpoint() {
#if !defined(FDP_TEST_PYTHON)
        QSKIP("no Python configured for the mock dCache");
#else
        QTemporaryDir root;
        QVERIFY(QDir(root.path()).mkpath("amsc/public/dune"));
        QFile f(root.path() + "/amsc/public/dune/hello.txt");
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("hello\n");
        f.close();
        quint16 port = freePort(), closed = freePort();
        QProcess mock;
        mock.start(FDP_TEST_PYTHON, {"-u", FDP_TEST_MOCK_DCACHE, "--port", QString::number(port), "--root", root.path()});
        QVERIFY(mock.waitForStarted(10000));
        QByteArray out;
        QTRY_VERIFY_WITH_TIMEOUT((out += mock.readAllStandardOutput()).contains("mock dCache") ||
                                     mock.state() != QProcess::Running,
                                 10000);
        if (mock.state() != QProcess::Running) qWarning() << mock.readAllStandardError();
        QCOMPARE(mock.state(), QProcess::Running);

        fdp::Config cfg = fdp::Config::defaults();
        cfg.webdav_url = "http://127.0.0.1:" + std::to_string(closed);   // configured endpoint: nothing listens
        cfg.token_dir = root.path().toStdString();
        cfg.honor_env_token = false;
        cfg.retries = 0;
        cfg.connect_timeout = 2;
        auto client = std::make_shared<fdp::Client>(cfg);
        RemoteBrowser b(client);
        auto *view = b.findChild<QTreeView *>();
        QVERIFY(view);
        const QString base = "http://127.0.0.1:" + QString::number(port);

        b.navigate(base + "/amsc/public/dune");
        QCOMPARE(b.currentPath(), base + "/amsc/public/dune");
        QTRY_COMPARE_WITH_TIMEOUT(view->model()->rowCount(), 1, 10000);   // listed on the explicit server
        QModelIndex row = view->model()->index(0, 0);
        QCOMPARE(row.data(RemoteModel::PathRole).toString(), base + "/amsc/public/dune/hello.txt");
        view->selectionModel()->select(row, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        QCOMPARE(b.selectedPaths(), QStringList{base + "/amsc/public/dune/hello.txt"});
        QCOMPARE(b.targetDirectory(), base + "/amsc/public/dune");
        b.refresh();
        QCOMPARE(b.currentPath(), base + "/amsc/public/dune");

        // A bare path, or a URL naming the configured endpoint, is the default endpoint.
        b.navigate("/amsc/public");
        QCOMPARE(b.currentPath(), QString("/amsc/public"));
        b.navigate("http://127.0.0.1:" + QString::number(closed) + "/amsc/public");
        QCOMPARE(b.currentPath(), QString("/amsc/public"));

        mock.kill();
        mock.waitForFinished(5000);
#endif
    }
};

QTEST_MAIN(FdpQtTest)
#include "test_qt.moc"
