// JsonTree.hpp - read-only tree view of a JSON document (MetaCat records).
#pragma once

#include <QJsonValue>
#include <QTreeWidget>

class JsonTree : public QTreeWidget {
    Q_OBJECT
public:
    explicit JsonTree(QWidget *parent = nullptr);
    void setJson(const QByteArray &json);
    void setValue(const QJsonValue &value);
    void showMessage(const QString &text);

private:
    void add(QTreeWidgetItem *parent, const QString &key, const QJsonValue &v);
};
