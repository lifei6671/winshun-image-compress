#pragma once
#include <QCoreApplication>
#include <QVariant>

// Set once after constructing the application; workers use their own launcher.
inline bool portableEdition() {
    const auto *app = QCoreApplication::instance();
    return app && app->property("imageCompressPortable").toBool();
}
inline void configureEdition(QCoreApplication &app, bool portable) {
    app.setProperty("imageCompressPortable", portable);
    if (portable)
        QCoreApplication::setLibraryPaths({QCoreApplication::applicationDirPath() + "/runtime"});
}
