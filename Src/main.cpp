#include <QApplication>

#include "NApplication.h"
#include "NDefine.h"

int main(int argc, char* argv[])
{
    QApplication qtApp(argc, argv);
    QApplication::setApplicationName(NoAdZip::APP_NAME);
    QApplication::setApplicationVersion(NoAdZip::APP_VERSION);

    NoAdZip::NApplication app;
    if(!app.Initialize())
    {
        return EXIT_FAILURE;
    }

    const int exitCode = QApplication::exec();
    return exitCode;
}
