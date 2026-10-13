// TokenStatusWidget.hpp - role selector with token expiry and "Get token".
#pragma once

#include <fdp/client.hpp>

#include <QWidget>

#include <memory>

class QComboBox;
class QLabel;
class QPushButton;

class TokenStatusWidget : public QWidget {
    Q_OBJECT
public:
    TokenStatusWidget(std::shared_ptr<fdp::Client> client, QWidget *parent = nullptr);

public slots:
    void reloadRoles();
    void refresh();
    void fetch(const QString &role = {});

signals:
    void logLine(const QString &line);

private:
    std::shared_ptr<fdp::Client> client_;
    QComboBox *roles_;
    QLabel *state_;
    QPushButton *get_;
};
