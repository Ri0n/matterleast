# SPDX-License-Identifier: MIT
"""Give Android Qt archives distinct JNI hooks and generate the one JVM entry point."""
import pathlib
import re
import subprocess
import sys

sdk = pathlib.Path(sys.argv[1])
# QtCore establishes the VM before any QJniEnvironment is constructed.
components = ("Qt6Core", "Qt6Quick", "Qt6Multimedia", "qtforandroid",
              "androidmediaplugin", "Qt6FFmpegMediaPluginImpl")
hooks = {}
for archive in sorted(sdk.rglob("*.a")):
    symbols = subprocess.check_output(["llvm-nm", "--defined-only", "--extern-only", archive], text=True)
    matches = re.findall(r"\bT JNI_OnLoad$", symbols, re.M)
    if not matches:
        continue
    name = re.sub(r"(?:_arm64-v8a)?\.a$", "", archive.name)
    component = next((key for key in components if name == "lib" + key or name.endswith("_" + key)), None)
    if not component or component in hooks or len(matches) != 1:
        raise SystemExit(f"Unexpected JNI registration in {archive}")
    hook = "ml_init_" + component
    hooks[component] = hook
    subprocess.run(["llvm-objcopy", "--redefine-sym", "JNI_OnLoad=" + hook, archive], check=True)

missing = set(components) - hooks.keys()
if missing:
    raise SystemExit(f"Missing Qt JNI hooks: {sorted(missing)}")
with (sdk / "AndroidJni.cpp").open("w") as out:
    print('#include <jni.h>', file=out)
    for key in components:
        print(f'extern "C" jint JNICALL {hooks[key]}(JavaVM*, void*);', file=out)
    print('extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void* reserved) {', file=out)
    for key in components:
        print(f'    if ({hooks[key]}(vm, reserved) < JNI_VERSION_1_1) return JNI_ERR;', file=out)
    print('    return JNI_VERSION_1_6;\n}', file=out)
