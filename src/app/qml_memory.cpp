#include "qml_memory.hpp"

#include <QByteArrayView>
#include <QtGlobal>

namespace seventhslide::app {

void collect_qml_garbage_whole()
{
    // Qt reads it as each engine starts; 0 turns the steps off.
    if (!qEnvironmentVariableIsSet("QV4_GC_TIMELIMIT")) {
        qputenv("QV4_GC_TIMELIMIT", "0");
    }
}

}  // namespace seventhslide::app
