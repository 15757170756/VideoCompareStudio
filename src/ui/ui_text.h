#pragma once

#include <QCoreApplication>
#include <QString>

namespace vcs {

inline QString uiText(const char* source)
{
    return QCoreApplication::translate("VcsUi", source);
}

} // namespace vcs
