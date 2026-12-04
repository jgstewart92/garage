"""Cold-launch the signed production APK in the synthetic emulator after the debug sibling checks."""
import argparse
import hashlib
from pathlib import Path
import subprocess

from emulator_ui import Emulator, PACKAGE, until


def launch_release(emulator, apk, evidence):
    installed_path = emulator.adb("shell", "pm", "path", PACKAGE).strip()
    if not installed_path.startswith("package:/data/app/"):
        raise RuntimeError("Run the synthetic garage acceptance first")
    if "Success" not in emulator.adb("install", "-r", apk):
        raise RuntimeError("Signed release could not be installed")
    installed_path = emulator.adb("shell", "pm", "path", PACKAGE).strip().removeprefix("package:")
    installed_apk = emulator.adb("exec-out", "cat", installed_path, binary=True)
    if hashlib.sha256(installed_apk).digest() != hashlib.sha256(apk.read_bytes()).digest():
        raise RuntimeError("Installed release differs from its APK")
    debug = subprocess.run([*emulator.cmd, "shell", "run-as", PACKAGE, "true"], capture_output=True)
    if debug.returncode == 0:
        raise RuntimeError("Production launch requires a nondebuggable build")
    emulator.adb("shell", "am", "force-stop", PACKAGE)
    status = emulator.adb("shell", "am", "start", "-W", "-n", PACKAGE + "/.GarageActivity")
    if "Status: ok" not in status:
        raise RuntimeError("Production launcher failed")

    def has_service():
        tree = emulator.tree()
        values = [value for node in tree.iter("node") if node.get("package") == PACKAGE
                  for value in (node.get("text", ""), node.get("content-desc", ""))]
        page = "\n".join(values)
        return "Next maintenance" in page and "Oil change" in page and "2028-03-29" in page

    until(has_service, "Signed release did not render its saved task", 25)
    emulator.capture(evidence / "android-release-due.png")
    print("PASS nondebuggable production cold launch from launcher renders saved oil task and due date")
    print("Production APK SHA-256 " + hashlib.sha256(installed_apk).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--adb-port", type=int, required=True)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--apk", type=Path, required=True)
    parser.add_argument("--evidence", type=Path, required=True)
    args = parser.parse_args()
    launch_release(Emulator(args.adb_port, args.serial), args.apk, args.evidence)
