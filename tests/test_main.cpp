#include "test_harness.h"

#include <QCoreApplication>

#ifdef USDCC_TESTS_FBX_DIR
#include <pxr/base/plug/registry.h>
#endif

int main(int argc, char** argv) {
    // Some code under test (UndoManager's QUndoStack) expects a Qt application
    // object; nothing here needs a GUI.
    QCoreApplication app(argc, argv);
#ifdef USDCC_TESTS_FBX_DIR
    // The FBX file format, which the app's plugin manager registers
    // (docs/in-progress/MESH_IMPORT.md §8.1).
    PXR_NS::PlugRegistry::GetInstance().RegisterPlugins(USDCC_TESTS_FBX_DIR);
#endif
    return usdcc::test::runTests(argc, argv);
}
