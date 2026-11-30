// main.cpp - fdp-qt: Qt6 GUI for Fermi Data Platform transfers and metadata.
#include "MainWindow.hpp"

#include <fdp/config.hpp>
#include <fdp/error.hpp>

#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>
#include <QMessageBox>
#include <QThreadPool>
#include <QTimer>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("fdp-qt");
    QApplication::setOrganizationName("Fermilab");
    QApplication::setApplicationVersion(fdp::version());
    {
        QIcon icon;   // :/icons from data/icon/fdp-v2.icns (window / task-bar icon on Linux and Windows)
        for (int px : {16, 32, 128, 256, 512}) icon.addFile(QString(":/icons/fdp-%1.png").arg(px), QSize(px, px));
        QApplication::setWindowIcon(icon);
    }

    QCommandLineParser p;
    p.setApplicationDescription("File transfer and metadata browser for the Fermi Data Platform.");
    p.addHelpOption();
    p.addVersionOption();
    QCommandLineOption config({"c", "config"}, "Configuration file (YAML).", "FILE");
    QCommandLineOption env({"e", "env-file"}, ".env file.", "FILE");
    QCommandLineOption set({"s", "set"}, "Override a configuration key (repeatable).", "KEY=VALUE");
    QCommandLineOption remote({"r", "remote"}, "Initial FDP directory (default: the public area).", "PATH");
    QCommandLineOption local({"l", "local"}, "Initial local directory (default: home).", "DIR");
    QCommandLineOption threads({"j", "threads"}, "Concurrent background jobs (default 4).", "N", "4");
    QCommandLineOption shot("screenshot", "Save a PNG of the main window after --screenshot-delay ms and exit "
                                          "(documentation/tests; works with QT_QPA_PLATFORM=offscreen).", "FILE");
    QCommandLineOption delay("screenshot-delay", "Delay before --screenshot (default 4000 ms).", "MS", "4000");
    QCommandLineOption tab("tab", "Initial bottom tab: transfers, metadata, metacat, log.", "NAME");
    QCommandLineOption select("select", "Select this FDP entry (by name) after listing.", "NAME");
    p.addOptions({config, env, set, remote, local, threads, shot, delay, tab, select});
    p.process(app);

    std::shared_ptr<fdp::Client> client;
    try {
        fdp::Config cfg = fdp::Config::load(p.value(config).toStdString(), p.value(env).toStdString());
        for (const QString &kv : p.values(set)) {
            int eq = kv.indexOf('=');
            if (eq <= 0) throw fdp::Error(fdp::ErrorCode::Usage, ("--set expects KEY=VALUE: " + kv).toStdString());
            cfg.set(kv.left(eq).toStdString(), kv.mid(eq + 1).toStdString());
        }
        client = std::make_shared<fdp::Client>(cfg);
    } catch (const std::exception &e) {
        QMessageBox::critical(nullptr, "fdp-qt", QString::fromStdString(e.what()));
        return 3;
    }
    QThreadPool::globalInstance()->setMaxThreadCount(std::max(2, p.value(threads).toInt()));
    MainWindow w(client, p.value(remote), p.value(local));
    w.show();
    if (p.isSet(tab)) w.showTab(p.value(tab));
    if (p.isSet(select)) QTimer::singleShot(2500, &w, [&w, &p, &select] { w.selectRemote(p.value(select)); });
    if (p.isSet(shot)) {
        QString file = p.value(shot);
        QTimer::singleShot(p.value(delay).toInt(), &w, [&w, file] {
            w.grab().save(file);
            QApplication::quit();
        });
    }
    return app.exec();
}
