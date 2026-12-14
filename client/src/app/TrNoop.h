#pragma once
// QT_TRANSLATE_NOOP: marks text for lupdate without changing its value. An empty definition is provided for the
// Qt-free audio core (tests: telsiz_audio_core). At display time: QCoreApplication::translate(context, text).
#if __has_include(<QtCore/QtGlobal>)
#include <QtCore/QtGlobal>
#else
#define QT_TRANSLATE_NOOP(context, text) text
#endif
