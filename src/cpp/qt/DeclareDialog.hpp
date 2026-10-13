// DeclareDialog.hpp - generate, validate and declare MetaCat metadata for FDP files.
#pragma once

#include <fdp/client.hpp>

#include <QDialog>
#include <QJsonArray>

#include <memory>

class JsonTree;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;

class DeclareDialog : public QDialog {
    Q_OBJECT
public:
    DeclareDialog(std::shared_ptr<fdp::Client> client, const QStringList &remotePaths, QWidget *parent = nullptr);

signals:
    void logLine(const QString &line);

private slots:
    void generate();
    void validate();
    void declare();

private:
    void setBusy(bool busy, const QString &what = {});

    std::shared_ptr<fdp::Client> client_;
    QStringList paths_;
    QJsonArray files_;
    QLineEdit *namespace_, *dataset_, *description_, *dsDescription_, *extension_, *ownerRole_;
    QSpinBox *nsubdirs_;
    QComboBox *badNames_;
    QCheckBox *sha256_, *dryRun_;
    QListWidget *problems_;
    JsonTree *preview_;
    QLabel *status_;
    QPushButton *generateBtn_, *declareBtn_;
};
