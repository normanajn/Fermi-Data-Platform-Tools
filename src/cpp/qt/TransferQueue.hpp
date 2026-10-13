// TransferQueue.hpp - queue of get/put transfers with progress, cancel and retry.
#pragma once

#include <fdp/client.hpp>

#include <QAbstractTableModel>
#include <QPointer>
#include <QStringList>
#include <QTableView>

#include <memory>
#include <vector>

class Job;

struct TransferSpec {
    enum class Kind { Get, Put };
    Kind kind = Kind::Get;
    QStringList sources;
    QString destination;
    bool recursive = false;
    bool replace = false;
    bool skip_existing = false;
};

class TransferModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column { Kind, Source, Destination, ProgressCol, Size, Rate, Status, ColumnCount };
    enum class State { Queued, Running, Done, Failed, Cancelled };

    struct Row {
        int id = 0;
        TransferSpec spec;
        State state = State::Queued;
        qint64 done = 0, total = -1;
        int file_index = 0, file_count = 0;
        double rate = 0;          // bytes/s
        qint64 started_ms = 0;
        QString message;
        QPointer<Job> job;
    };

    explicit TransferModel(QObject *parent = nullptr) : QAbstractTableModel(parent) {}
    int rowCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : int(rows_.size()); }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : ColumnCount; }
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation o, int role) const override;

    int add(const TransferSpec &spec);
    Row *row(int id);
    const Row &at(int r) const { return rows_[size_t(r)]; }
    void changed(int id);
    void removeFinished();

private:
    std::vector<Row> rows_;
    int next_id_ = 1;
};

class TransferQueue : public QTableView {
    Q_OBJECT
public:
    TransferQueue(std::shared_ptr<fdp::Client> client, QWidget *parent = nullptr);
    int enqueue(const TransferSpec &spec);
    TransferModel *transferModel() const { return model_; }
    int active() const;

public slots:
    void cancelSelected();
    void retrySelected();
    void clearFinished();

signals:
    void transferFinished(int id, bool ok, const QString &summary);
    void logLine(const QString &line);

private:
    void start(int id);
    std::shared_ptr<fdp::Client> client_;
    TransferModel *model_;
};
