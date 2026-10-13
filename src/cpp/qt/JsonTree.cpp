// JsonTree.cpp - read-only tree view of a JSON document.
#include "JsonTree.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>

JsonTree::JsonTree(QWidget *parent) : QTreeWidget(parent) {
    setColumnCount(2);
    setHeaderLabels({tr("Key"), tr("Value")});
    header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    setAlternatingRowColors(true);
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QTreeWidgetItem *item = itemAt(pos);
        if (!item) return;
        QMenu menu;
        menu.addAction(tr("Copy value"), [item] { QApplication::clipboard()->setText(item->text(1)); });
        menu.addAction(tr("Copy key"), [item] { QApplication::clipboard()->setText(item->text(0)); });
        menu.exec(viewport()->mapToGlobal(pos));
    });
}

void JsonTree::showMessage(const QString &text) {
    clear();
    auto *item = new QTreeWidgetItem(this);
    item->setText(0, text);
    item->setFirstColumnSpanned(true);
}

void JsonTree::setJson(const QByteArray &json) {
    QJsonParseError err{};
    QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError) {
        showMessage(tr("invalid JSON: %1").arg(err.errorString()));
        return;
    }
    setValue(doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object()));
}

void JsonTree::setValue(const QJsonValue &value) {
    clear();
    if (value.isObject()) {
        const QJsonObject o = value.toObject();
        for (auto it = o.begin(); it != o.end(); ++it) add(nullptr, it.key(), it.value());
    } else if (value.isArray()) {
        const QJsonArray a = value.toArray();
        for (int i = 0; i < a.size(); ++i) add(nullptr, QStringLiteral("[%1]").arg(i), a[i]);
    } else {
        add(nullptr, QString(), value);
    }
    expandToDepth(1);
}

void JsonTree::add(QTreeWidgetItem *parent, const QString &key, const QJsonValue &v) {
    auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(this);
    item->setText(0, key);
    switch (v.type()) {
    case QJsonValue::Object: {
        const QJsonObject o = v.toObject();
        item->setText(1, tr("{%n key(s)}", nullptr, o.size()));
        for (auto it = o.begin(); it != o.end(); ++it) add(item, it.key(), it.value());
        break;
    }
    case QJsonValue::Array: {
        const QJsonArray a = v.toArray();
        item->setText(1, tr("[%n item(s)]", nullptr, a.size()));
        for (int i = 0; i < a.size(); ++i) add(item, QStringLiteral("[%1]").arg(i), a[i]);
        break;
    }
    case QJsonValue::Double: {
        double d = v.toDouble();
        QString text = (d == static_cast<double>(static_cast<qint64>(d))) ? QString::number(static_cast<qint64>(d))
                                                                          : QString::number(d, 'g', 16);
        // Timestamps: show the date as a tooltip.
        if (key.endsWith(QLatin1String("timestamp")) && d > 1e9)
            item->setToolTip(1, QDateTime::fromSecsSinceEpoch(static_cast<qint64>(d)).toString(Qt::ISODate));
        item->setText(1, text);
        break;
    }
    case QJsonValue::Bool: item->setText(1, v.toBool() ? "true" : "false"); break;
    case QJsonValue::Null: item->setText(1, "null"); break;
    default: item->setText(1, v.toString()); item->setToolTip(1, v.toString());
    }
}
