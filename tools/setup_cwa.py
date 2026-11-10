"""Build the optional C accelerator for CWA packing tools."""
import os
from pathlib import Path
from setuptools import Extension, setup
os.chdir(Path(__file__).resolve().parent)
setup(
    name="cwa-codec-native",
    version="2.0.0",
    ext_modules=[Extension("cwa_codec_native", ["cwa_codec_native.c"])],
)
