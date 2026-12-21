"""Exercise the real G2D layout and HDR coefficient checks on the CI host."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


class G2DFormats(unittest.TestCase):
    def test_buffer_layouts_and_coefficient_banks(self):
        tests = Path(__file__).resolve().parent
        driver = tests.parents[2] / "drivers/media/platform/samsung/exynos-g2d"
        with tempfile.TemporaryDirectory() as tmp:
            test = Path(tmp) / "g2d-formats"
            subprocess.run(
                [os.environ.get("HOSTCC", "cc"), "-std=c11", "-Wall", "-Wextra",
                 "-Werror", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                 "-I", str(driver), str(tests / "g2d_formats.c"), "-o", str(test)],
                check=True,
            )
            subprocess.run([str(test)], check=True)
