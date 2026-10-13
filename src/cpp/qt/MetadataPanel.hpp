// MetadataPanel.hpp - storage details and MetaCat record of the selected FDP entry.
#pragma once

#include <fdp/client.hpp>

#include <QJsonObject>
#include <QWidget>

#include <memory>

class JsonTree;
class QLabel;
class QFormLayout;

class MetadataPanel : public QWidget {
    Q_OBJECT
public:
    MetadataPanel(std::shared_ptr<fdp::Client> client, QWidget *parent = nullptr);

public slots:
    void showEntry(const QJsonObject &entry);

signals:
    void logLine(const QString &line);

private:
    std::shared_ptr<fdp::Client> client_;
    QString current_;
    QLabel *path_, *size_, *mtime_, *checksum_, *url_, *role_, *did_;
    JsonTree *tree_;
};
