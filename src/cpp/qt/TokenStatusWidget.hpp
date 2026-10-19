// TokenStatusWidget.hpp - role selector with token expiry, "Get token",
// "Renew" and "Rescan".  The roles offered are the roles map plus every role
// with a token on disk (TokenManager::discover), rescanned every 15 s.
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
    void fetch(const QString &role = {}, bool force = false);
    // Select the role the roles map uses for reading path (no change for public paths).
    void followPath(const QString &path);

signals:
    void logLine(const QString &line);

private:
    std::shared_ptr<fdp::Client> client_;
    QComboBox *roles_;
    QLabel *state_;
    QPushButton *get_;
    QPushButton *renew_;
    QPushButton *rescan_;
};
