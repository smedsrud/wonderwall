#include "main_window.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("WonderWall"));
    QApplication::setOrganizationName(QStringLiteral("WonderWall"));

    MainWindow window;
    window.show();

    return app.exec();
}
