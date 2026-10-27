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
    // What to write to the YAML file at path: that file's own settings with
    // only the values edited in the dialog changed, so overrides from FDP_*,
    // .env and --set are not made permanent.
    fdp::Config fileResult(const std::string &path) const;
    QString savePath() const;

private:
    fdp::Config base_;
    QMap<QString, QLineEdit *> fields_;
    QTableWidget *roles_;
    QLineEdit *path_;
};
