"""tools/deploy.py's check that a Linux deploy loads every library from itself or the
system, on what ldd reports for one file: a library a graphics driver installs may be
missing where the release is built."""

import sys
import unittest
from pathlib import Path, PurePosixPath

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools" / "ci"))
import deploy

DEPLOY = PurePosixPath("/tmp/usdcc-1.0")
DENOISER = DEPLOY / "plugin/usd/hdUcr/lib/libOpenImageDenoise_device_cuda.so.2.5.1"


class LinuxLoadProblemsTest(unittest.TestCase):
    def test_deploy_and_system_libraries_pass(self):
        loaded = {
            "libOpenImageDenoise_core.so.2.5.1": f"{DEPLOY}/plugin/usd/hdUcr/lib/libOpenImageDenoise_core.so.2.5.1",
            "libtbb.so.12": f"{DEPLOY}/lib/libtbb.so.12",
            "libstdc++.so.6": "/lib/x86_64-linux-gnu/libstdc++.so.6",
            "libGL.so.1": "/usr/lib/x86_64-linux-gnu/libGL.so.1",
        }
        self.assertEqual(deploy.linux_load_problems(DEPLOY, DENOISER, loaded), [])

    def test_missing_driver_library_passes(self):
        self.assertIn("libcuda.so.1", deploy.DRIVER_LIBRARIES)
        self.assertEqual(deploy.linux_load_problems(DEPLOY, DENOISER, {"libcuda.so.1": None}), [])

    def test_driver_library_of_the_system_passes(self):
        loaded = {"libcuda.so.1": "/usr/lib/x86_64-linux-gnu/libcuda.so.1"}
        self.assertEqual(deploy.linux_load_problems(DEPLOY, DENOISER, loaded), [])

    def test_driver_library_from_elsewhere_fails(self):
        loaded = {"libcuda.so.1": "/opt/cuda/lib64/libcuda.so.1"}
        self.assertEqual(deploy.linux_load_problems(DEPLOY, DENOISER, loaded),
                         ["plugin/usd/hdUcr/lib/libOpenImageDenoise_device_cuda.so.2.5.1: "
                          "libcuda.so.1 from /opt/cuda/lib64/libcuda.so.1"])

    def test_any_other_missing_library_fails(self):
        loaded = {"libcuda.so.1": None, "libtbb.so.12": None}
        self.assertEqual(deploy.linux_load_problems(DEPLOY, DENOISER, loaded),
                         ["plugin/usd/hdUcr/lib/libOpenImageDenoise_device_cuda.so.2.5.1: libtbb.so.12 not found"])

    def test_library_of_the_build_fails(self):
        loaded = {"libusd_tf.so": "/home/runner/work/_temp/deps/usd/lib/libusd_tf.so"}
        self.assertEqual(deploy.linux_load_problems(DEPLOY, DEPLOY / "bin/usdcc", loaded),
                         ["bin/usdcc: libusd_tf.so from /home/runner/work/_temp/deps/usd/lib/libusd_tf.so"])

    def test_folder_that_only_starts_as_the_deploy_fails(self):
        loaded = {"libusd_tf.so": f"{DEPLOY}-old/lib/libusd_tf.so"}
        self.assertEqual(len(deploy.linux_load_problems(DEPLOY, DEPLOY / "bin/usdcc", loaded)), 1)


if __name__ == "__main__":
    unittest.main()
