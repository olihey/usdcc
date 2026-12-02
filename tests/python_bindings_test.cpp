// Where the three binding systems meet (pybind11, pxr_boost::python, Shiboken6): objects
// handed from one to another, and what each one's own machinery is left with afterwards.
#include "python_test_app.h"
#include "test_harness.h"

#include "usdcc/scripting/python_runtime.h"

#include <string>

using usdcc::test::pythonTestApp;

namespace {
bool python(const std::string& code) { return pythonTestApp().python.runString(code, "<bindings test>"); }
}  // namespace

// The pybind11 module unwraps Usd.Stage objects with pxr_boost::python::extract<> and makes a
// pxr_boost::python class of its own (usdcc.assets.Context). A pybind11 type_caster doing
// the same in M2 left pxr's argument matching broken (docs/PLAN.md open question 11): check
// it still picks and refuses overloads after each of these.
USDCC_TEST(python_bindings_pxr_matching) {
    CHECK(python(R"(
import usdcc.assets, usdcc.primvars, usdcc.validation
from pxr import Ar, Gf, Sdf, Usd, UsdGeom, Vt

stage = Usd.Stage.CreateInMemory()
mesh = UsdGeom.Mesh.Define(stage, "/m")
mesh.CreatePointsAttr([(0, 0, 0), (1, 0, 0), (0, 1, 0)])
mesh.CreateFaceVertexCountsAttr([3])
mesh.CreateFaceVertexIndicesAttr([0, 1, 2])

usdcc.validation.run(stage)
usdcc.primvars.info(mesh.GetPrim())
usdcc.primvars.author(mesh.GetPrim(), "audit", [(1, 0, 0), (0, 1, 0), (0, 0, 1)], "color3f[]", "vertex")
assert list(mesh.GetPrim().GetAttribute("primvars:audit").Get()) == [Gf.Vec3f(1, 0, 0), Gf.Vec3f(0, 1, 0), Gf.Vec3f(0, 0, 1)]
context = usdcc.assets.context()

def matching():
    prim = stage.GetPrimAtPath(Sdf.Path("/m"))
    assert prim and prim.GetPath() == Sdf.Path("/m"), prim
    assert UsdGeom.Mesh(prim).GetPointsAttr().Get() == Vt.Vec3fArray([(0, 0, 0), (1, 0, 0), (0, 1, 0)])
    assert Gf.Vec3d(1, 2, 3) + Gf.Vec3d(1, 1, 1) == Gf.Vec3d(2, 3, 4)
    assert Ar.ResolverContext(context).Get() == [context]
    assert type(Ar.ResolverContext(context).Get()[0]) is usdcc.assets.Context
    try:
        stage.GetPrimAtPath(3.5)
    except Exception as error:
        assert "did not match C++ signature" in str(error), error
    else:
        raise AssertionError("a float was taken for an Sdf.Path")

matching()
for wrong in ("not a stage", mesh.GetPrim(), None):
    try:
        usdcc.primvars._native.primvar_info(wrong, "/m", None, True, True, False)
    except (TypeError, ValueError):
        pass
    else:
        raise AssertionError("primvar_info() took %r for a stage" % (wrong,))
matching()
)"),
          "pxr's own argument matching is intact after usdcc's calls into pxr_boost::python");
}

#if USDCC_TEST_HAS_PYSIDE
// Qt objects cross from PySide to C++ as bare addresses (shiboken6.getCppPointer), which C++
// casts back to the type it expects: the Python side has to refuse anything else first.
USDCC_TEST(python_bindings_qt_addresses) {
    CHECK(python(R"(
import usdcc.render
from PySide6 import QtGui

class Native:
    images = None
    def finished(self, images):
        self.images = images

native = Native()
task = usdcc.render.Task(native)
try:
    task.finished({"color": QtGui.QPixmap(2, 2)})
except TypeError as error:
    assert "QImage" in str(error) and "color" in str(error), error
else:
    raise AssertionError("finished() took a QPixmap")
assert native.images is None, "nothing reached C++"
image = QtGui.QImage(2, 2, QtGui.QImage.Format.Format_RGBA32FPx4)
task.finished({"color": image})
assert list(native.images) == ["color"] and native.images["color"] != 0, native.images
)"),
          "Task.finished() hands C++ only QImages");
    CHECK(python(R"(
import shiboken6, usdcc.ui
from PySide6 import QtWidgets

panel = usdcc.ui.ViewPanel()
panel.widget = QtWidgets.QLabel("gone")
shiboken6.delete(panel.widget)
try:
    panel.busy("late")
except RuntimeError as error:
    assert "deleted" in str(error), error
else:
    raise AssertionError("busy() on a deleted widget didn't raise")
)"),
          "ViewPanel.busy() raises, not crashes, once its widget is deleted");
}
#endif
