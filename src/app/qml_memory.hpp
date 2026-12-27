#pragma once

// How the QML engine frees memory, set before the first engine is made.

#include <QByteArrayView>
#include <QtGlobal>

namespace seventhslide::app {

/// The QML engine collects its garbage in one go rather than in steps
/// between frames, unless QV4_GC_TIMELIMIT already says otherwise. Qt's
/// stepwise collection (since Qt 6.8) can free the storage of a QML object's
/// own properties and functions while a large component is still being made
/// (the slide editor, with its dropdowns): those objects then warn "Cannot
/// find member data", and calling their functions fails. That was seen on
/// Windows' Qt 6.12. Collecting in one go is what Qt did before 6.8. Before
/// the first QML engine.
inline void collect_qml_garbage_whole()
{
    // Qt reads it as each engine starts; 0 turns the steps off.
    if (!qEnvironmentVariableIsSet("QV4_GC_TIMELIMIT")) {
        qputenv("QV4_GC_TIMELIMIT", "0");
    }
}

}  // namespace seventhslide::app
