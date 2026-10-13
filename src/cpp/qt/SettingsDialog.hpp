// SettingsDialog.hpp - edit the main configuration keys and the roles map.
#pragma once

#include <fdp/config.hpp>

#include <QDialog>
#include <QMap>

class QLineEdit;
class QTableWidget;

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    SettingsDialog(const fdp::Config &config, QWidget *parent = nullptr);
    // Configuration with the edits applied (throws fdp::Error on bad values).
    fdp::Config result() const;
    QString savePath() const;

private:
    fdp::Config base_;
    QMap<QString, QLineEdit *> fields_;
    QTableWidget *roles_;
    QLineEdit *path_;
};
