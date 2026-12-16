#include "main_window.h"

#include <QFont>
#include <QLabel>
#include <QVBoxLayout>
#include <QWidget>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("WonderWall"));
    resize(1100, 700);

    auto *central = new QWidget(this);
    auto *layout = new QVBoxLayout(central);
    layout->setContentsMargins(24, 24, 24, 24);

    auto *title = new QLabel(QStringLiteral("WonderWall"), central);
    QFont titleFont = title->font();
    titleFont.setPointSize(24);
    titleFont.setBold(true);
    title->setFont(titleFont);

    auto *status = new QLabel(
        QStringLiteral("Native application shell — external window integration is not implemented yet."),
        central);
    status->setWordWrap(true);

    layout->addWidget(title);
    layout->addWidget(status);
    layout->addStretch();
    setCentralWidget(central);
}
