#!/bin/sh -e
# Needs: aapt dalvik-exchange apksigner zipalign android-sdk-platform-23 and a JDK
cd "$(dirname "$0")"
JAR=/usr/lib/android-sdk/platforms/android-23/android.jar
rm -rf out && mkdir -p out/classes
javac --release 8 -cp $JAR -d out/classes *.java
dalvik-exchange --dex --min-sdk-version=26 --output=out/classes.dex out/classes
aapt package -f -M AndroidManifest.xml -S res -I $JAR --min-sdk-version 26 --target-sdk-version 33 -F out/u.apk
(cd out && aapt add u.apk classes.dex >/dev/null)
zipalign -f 4 out/u.apk out/a.apk
[ -f debug.keystore ] || keytool -genkeypair -keystore debug.keystore -storepass android -alias k -keyalg RSA -validity 10000 -dname CN=TextCE
apksigner sign --ks debug.keystore --ks-pass pass:android --out ../release/TextCE.apk out/a.apk
