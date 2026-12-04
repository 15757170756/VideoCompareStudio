#include "ui/frame_step_button.h"

#include <QApplication>
#include <QEventLoop>
#include <QMouseEvent>

#include <iostream>

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QToolButton button;
    button.resize(40, 30);
    button.show();

    int taps = 0;
    int repeats = 0;
    vcs::connectStepButton(&button, [&](bool repeat) {
        if (repeat) ++repeats;
        else ++taps;
    });

    auto sendClickPhase = [&button](QEvent::Type phase, Qt::MouseButtons buttons) {
        const QPointF center = button.rect().center();
        QMouseEvent event(phase, center, button.mapToGlobal(center.toPoint()),
                          Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(&button, &event);
    };
    auto wait = [](int milliseconds) {
        QEventLoop loop;
        QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
        loop.exec();
    };

    sendClickPhase(QEvent::MouseButtonPress, Qt::LeftButton);
    if (taps != 1 || repeats != 0) {
        std::cerr << "A press must step immediately and only once before the repeat delay.\n";
        return 1;
    }
    wait(680);
    sendClickPhase(QEvent::MouseButtonRelease, Qt::NoButton);
    const int repeatsAtRelease = repeats;
    wait(200);
    if (taps != 1 || repeatsAtRelease < 2 || repeats != repeatsAtRelease) {
        std::cerr << "A hold must repeat and releasing the button must stop new steps.\n";
        return 1;
    }
    return 0;
}
