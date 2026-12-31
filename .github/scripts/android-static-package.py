# SPDX-License-Identifier: MIT
"""Stage the standard ARM64 Java shell without androiddeployqt's shared Qt loader list."""
import json
from pathlib import Path
import shutil
import sys
import xml.etree.ElementTree as ET
from xml.sax.saxutils import quoteattr

sdk, build, output = map(Path, sys.argv[1:4])
settings, = (build / "sources/mobile").glob("*deployment-settings*.json")
config = json.loads(settings.read_text())
abi = "arm64-v8a"
binary = config["application-binary"]
package = config["android-package-name"]
output.mkdir()
for source in (sdk / "src/android/templates", sdk / "src/3rdparty/gradle",
               Path(config["android-package-source-directory"])):
    shutil.copytree(source, output, dirs_exist_ok=True)
libs = output / "libs"
(libs / abi).mkdir(parents=True)
shutil.copyfile(build / "application.so", libs / abi / f"lib{binary}_{abi}.so")
for jar in (sdk / "jar").glob("Qt6Android*.jar"):
    shutil.copyfile(jar, libs / jar.name)
if not (libs / "Qt6Android.jar").is_file():
    raise SystemExit("Missing Android Java bindings")

# The loader selects its ABI from qt_libs. An empty name skips preloading,
# then loadMainLibrary loads the JNI entry point exactly once.
xml = output / "res/values/libs.xml"
data = xml.read_text().replace("<!-- %%INSERT_QT_LIBS%% -->", f"<item>{abi};</item>")
for key in ("USE_LOCAL_QT_LIBS", "BUNDLE_LOCAL_QT_LIBS"):
    data = data.replace(f"<!-- %%{key}%% -->", "1")
xml.write_text(data)
manifest = output / "AndroidManifest.xml"
data = manifest.read_text().replace("org.qtproject.example", package)
# Static Qt propagates plugin permissions through CMake. Respect the same
# removal markers as the manifest merger before injecting declarations.
removed = {node.get("{http://schemas.android.com/apk/res/android}name")
           for node in ET.fromstring(data).findall("uses-permission")
           if node.get("{http://schemas.android.com/tools}node") == "remove"}
permissions = {p["name"] for p in config["permissions"]} - removed
permissions.add("android.permission.ACCESS_NETWORK_STATE")
data = data.replace("<!-- %%INSERT_PERMISSIONS -->", "\n".join(
    f"<uses-permission android:name={quoteattr(name)} />" for name in sorted(permissions)))
for key, value in {"VERSION_CODE": config["android-version-code"],
                   "VERSION_NAME": config["android-version-name"], "APP_LIB_NAME": binary,
                   "APP_NAME": config["android-app-name"], "APP_ICON": config["android-app-icon"],
                   "APP_ARGUMENTS": ""}.items():
    data = data.replace(f"-- %%INSERT_{key}%% --", str(value))
manifest.write_text(data)
with (output / "gradle.properties").open("a") as properties:
    print(f"""
android.useAndroidX=true
qtAndroidDir={sdk}/src/android/java
androidPackageName={package}
androidCompileSdkVersion=android-36
qtMinSdkVersion={config["android-min-sdk-version"]}
qtTargetSdkVersion=37
androidNdkVersion=27.2.12479018
androidBuildToolsVersion={sys.argv[4]}
legacyPackaging=true
qtTargetAbiList={abi}
qtGradlePluginType=com.android.application
""", file=properties)
