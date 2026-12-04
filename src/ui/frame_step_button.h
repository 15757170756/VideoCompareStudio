#pragma once

#include <QTimer>
#include <QToolButton>

#include <functional>

namespace vcs {

inline void connectStepButton(QToolButton* button, std::function<void(bool)> step)
{
    auto* repeatTimer = new QTimer(button);
    QObject::connect(button, &QToolButton::pressed, button, [repeatTimer, step] {
        step(false);
        repeatTimer->start(350);
    });
    QObject::connect(button, &QToolButton::released, repeatTimer, &QTimer::stop);
    QObject::connect(repeatTimer, &QTimer::timeout, button, [button, repeatTimer, step] {
        if (!button->isVisible() || !button->isDown()) {
            repeatTimer->stop();
            return;
        }
        if (repeatTimer->interval() != 80) repeatTimer->setInterval(80);
        step(true);
    });
}

} // namespace vcs
