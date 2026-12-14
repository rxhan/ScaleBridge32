"""PlatformIO pre-script: inject firmware version into the build.

SB32_VERSION  = content of ./VERSION (SemVer, e.g. 0.1.0)
SB32_BUILD    = `git describe --always --dirty` (or "nogit")
SB32_ENV      = PlatformIO environment name (esp32, esp32c3, esp32s3)

For update tests the version can be overridden: SB32_VERSION_OVERRIDE=0.1.1 pio run ...
"""
import os
import subprocess

Import("env")  # noqa: F821  (provided by SCons)

root = env.subst("$PROJECT_DIR")  # noqa: F821
with open(os.path.join(root, "VERSION"), encoding="utf-8") as f:
    version = f.read().strip()
version = os.environ.get("SB32_VERSION_OVERRIDE") or version

try:
    build = subprocess.check_output(
        ["git", "describe", "--always", "--dirty", "--exclude", "*"],
        cwd=root, stderr=subprocess.DEVNULL, text=True).strip()
except Exception:
    build = "nogit"

env.Append(CPPDEFINES=[  # noqa: F821
    ("SB32_VERSION", env.StringifyMacro(version)),  # noqa: F821
    ("SB32_BUILD", env.StringifyMacro(build)),  # noqa: F821
    ("SB32_ENV", env.StringifyMacro(env["PIOENV"])),  # noqa: F821
])
print(f"ScaleBridge32 version {version} ({build}) for {env['PIOENV']}")  # noqa: F821
