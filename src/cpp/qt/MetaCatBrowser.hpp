// MetaCatBrowser.hpp - namespaces / datasets / files browser, MQL queries, session.
#pragma once

#include <fdp/client.hpp>

#include <QWidget>

#include <memory>

class JsonTree;
class QLabel;
class QLineEdit;
class QStandardItem;
class QStandardItemModel;
class QTreeView;
class QCheckBox;

class MetaCatBrowser : public QWidget {
    Q_OBJECT
public:
    MetaCatBrowser(std::shared_ptr<fdp::Client> client, QWidget *parent = nullptr);

public slots:
    void reload();
    void runQuery();
    void login();
    void logout();
    void updateSession();

signals:
    void logLine(const QString &line);
    void openStoragePath(const QString &path);

private:
    enum Kind { Namespace = 1, Dataset, File, QueryRoot };
    void expandItem(QStandardItem *item);
    void showItem(QStandardItem *item);

    std::shared_ptr<fdp::Client> client_;
    int reloadGen_ = 0;   // reload() number; older results are dropped
    QStandardItemModel *model_;
    QTreeView *tree_;
    JsonTree *details_;
    QLineEdit *query_;
    QCheckBox *withMeta_;
    QLabel *session_;
};
