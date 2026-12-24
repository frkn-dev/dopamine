<#
Builds the Android APK or AAB on the Windows build box (Windows counterpart of
deploy/build_android.sh).

  powershell -NoProfile -ExecutionPolicy Bypass -File deploy\build_android_windows.ps1
  powershell ... -File deploy\build_android_windows.ps1 -Abis arm64-v8a,armeabi-v7a -Artifact apk
  powershell ... -File deploy\build_android_windows.ps1 -Artifact aab

Requires the toolchain installed by deploy\setup_android_windows.ps1:
  C:\tools\jdk21, C:\tools\jdk17,
  C:\Android\Sdk (platform-tools, android-35, build-tools 35, NDK 26.1.10909125),
  C:\Qt\6.10.1\msvc2022_64 (host) and one C:\Qt\6.10.1\android_<abi> kit per ABI.

Release signing comes from env: ANDROID_KEYSTORE_PATH, ANDROID_KEYSTORE_KEY_ALIAS,
ANDROID_KEYSTORE_KEY_PASS (as in client\android\build.gradle.kts);
run_android_build_win.ps1 sets them from C:\setup.

16 KB page size (Play policy for 64-bit ABIs): NDK r26 ships a 4 KB-aligned
libc++_shared.so, so after androiddeployqt the NDK r28 build from
client\3rd-prebuilt\3rd-prebuilt\libcxx\android\<abi>\ is copied over it.
#>

[CmdletBinding()]
param(
    [string[]]$Abis = @('arm64-v8a'),
    [ValidateSet('apk', 'aab')][string]$Artifact = 'apk',
    [ValidateSet('release', 'debug')][string]$BuildType = 'release',
    [string]$JdkDir = 'C:\tools\jdk21',
    [string]$SdkRoot = 'C:\Android\Sdk',
    [string]$QtRoot = 'C:\Qt',
    [string]$QtVersion = '6.10.1',
    [string]$NdkVersion = '26.1.10909125'
)

$ErrorActionPreference = 'Stop'
function Say($m) { Write-Output ("[{0}] {1}" -f (Get-Date -Format 'HH:mm:ss'), $m) }

$repo = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $repo 'deploy\build'
$qtHost = Join-Path $QtRoot "$QtVersion\msvc2022_64"
$ndkDir = Join-Path $SdkRoot "ndk\$NdkVersion"
$abiList = ($Abis -join ';')

# The first ABI selects the Qt kit used for the qt-cmake configure step;
# androiddeployqt pulls the other ABIs from their own kits.
$firstAbi = $Abis[0]
$qtKit = switch ($firstAbi) {
    'arm64-v8a'   { 'android_arm64_v8a' }
    'armeabi-v7a' { 'android_armv7' }
    default       { 'android_' + ($firstAbi -replace '-', '_') }
}
$qtAndroid = Join-Path $QtRoot "$QtVersion\$qtKit"

foreach ($p in @(
    (Join-Path $JdkDir 'bin\java.exe'),
    (Join-Path $qtAndroid 'bin\qt-cmake.bat'),
    (Join-Path $qtHost 'bin\androiddeployqt.exe'),
    (Join-Path $SdkRoot 'cmdline-tools\latest\bin\sdkmanager.bat'),
    $ndkDir
)) {
    if (-not (Test-Path $p)) { throw "missing toolchain component: $p" }
}
foreach ($abi in $Abis) {
    $prebuilt = Join-Path $repo "client\3rd-prebuilt\3rd-prebuilt\amneziawg\android\$abi\libwg-go.so"
    if (-not (Test-Path $prebuilt)) { throw "missing prebuilt for ${abi}: $prebuilt" }
}

$env:JAVA_HOME = $JdkDir
$env:ANDROID_SDK_ROOT = $SdkRoot
$env:ANDROID_HOME = $SdkRoot
$env:ANDROID_NDK_ROOT = $ndkDir
$env:QT_HOST_PATH = $qtHost
$env:PATH = (Join-Path $JdkDir 'bin') + ';' + $env:PATH

# The AGP :plugins project needs a Java 17 toolchain; JDK 21 as JAVA_HOME does not satisfy it.
$jdk17 = 'C:\tools\jdk17'
if (Test-Path (Join-Path $jdk17 'bin\javac.exe')) {
    $env:GRADLE_OPTS = "-Dorg.gradle.java.installations.paths=$jdk17"
    Say "gradle toolchain JDK: $jdk17"
} else {
    Say 'WARNING: C:\tools\jdk17 not found - gradle may fail on :plugins:compileJava'
}

Say "artifact:   $Artifact ($BuildType)"
Say "ABIs:       $abiList"
Say "Qt android: $qtAndroid"
Say "Qt host:    $qtHost"
Say "SDK:        $SdkRoot"
Say "NDK:        $ndkDir"

# 1) configure
Say 'configuring (qt-cmake)'
$qtCmake = Join-Path $qtAndroid 'bin\qt-cmake.bat'
& cmd.exe /c "`"$qtCmake`" -S `"$repo`" -B `"$buildDir`" -DQT_NO_GLOBAL_APK_TARGET_PART_OF_ALL=ON -DCMAKE_BUILD_TYPE=$BuildType -DQT_ANDROID_ABIS=`"$abiList`" -G Ninja"
if ($LASTEXITCODE -ne 0) { throw "qt-cmake failed: $LASTEXITCODE" }

# 2) build
Say 'building'
& cmd.exe /c "cmake --build `"$buildDir`" --config $BuildType"
if ($LASTEXITCODE -ne 0) { throw "build failed: $LASTEXITCODE" }

# 3) androiddeployqt (generates android-build; gradle is started explicitly below)
# With several ABIs Qt writes one deployment-settings json per ABI under
# android_abi_builds\ plus the top-level one next to the build root; only the
# top-level file describes the whole multi-ABI package, so prefer it.
$settings = Get-ChildItem -Path $buildDir -Filter 'android-*-deployment-settings.json' -Recurse |
    Where-Object { $_.FullName -notmatch '\\android_abi_builds\\' } |
    Select-Object -First 1
if (-not $settings) {
    $settings = Get-ChildItem -Path $buildDir -Filter 'android-*-deployment-settings.json' -Recurse |
        Select-Object -First 1
}
if (-not $settings) { throw 'android deployment settings json not found' }
$outAppDir = Split-Path -Parent $settings.FullName
$androidBuild = Join-Path $outAppDir 'android-build'
Say "deploying to $outAppDir"

# androiddeployqt starts gradle itself, and the AGP :plugins project needs the Java 17
# toolchain, so switch JAVA_HOME before packaging.
if (Test-Path (Join-Path $jdk17 'bin\javac.exe')) {
    $env:JAVA_HOME = $jdk17
    $jdk21Prefix = (Join-Path $JdkDir 'bin') + ';'
    $env:PATH = (Join-Path $jdk17 'bin') + ';' + ($env:PATH -replace [regex]::Escape($jdk21Prefix), '')
    Say "switched JAVA_HOME to $jdk17 for gradle"
}

$env:ANDROIDDEPLOYQT_RUN = '1'
$deployArgs = "--input `"$($settings.FullName)`" --output `"$androidBuild`""
if ($BuildType -eq 'release') { $deployArgs += ' --release' }
if ($Artifact -eq 'aab') { $deployArgs += ' --aab' }
$deployqt = Join-Path $qtHost 'bin\androiddeployqt.exe'
& cmd.exe /c "`"$deployqt`" $deployArgs"
if ($LASTEXITCODE -ne 0) { throw "androiddeployqt failed: $LASTEXITCODE" }

# 3b) 16 KB page size: NDK r26's libc++_shared.so is 4 KB-aligned and Play rejects it for 64-bit ABIs.
foreach ($abi in $Abis) {
    $r28 = Join-Path $repo "client\3rd-prebuilt\3rd-prebuilt\libcxx\android\$abi\libc++_shared.so"
    $target = Join-Path $androidBuild "libs\$abi\libc++_shared.so"
    if ((Test-Path $r28) -and (Test-Path $target)) {
        Copy-Item $r28 $target -Force
        Say "16KB libc++_shared for ${abi}: replaced"
    } else {
        Say "WARNING: no 16KB libc++_shared for ${abi} (looked for $r28)"
    }
}

# 4) gradle
$capType = $BuildType.Substring(0, 1).ToUpper() + $BuildType.Substring(1)
if ($Artifact -eq 'aab') {
    $gradleTask = 'bundle' + $capType
} else {
    $gradleTask = 'assemble' + $capType
}
Say "gradle $gradleTask"
& cmd.exe /c "cd /d `"$androidBuild`" && gradlew.bat --project-dir `"$androidBuild`" -DexplicitRun=1 $gradleTask"
if ($LASTEXITCODE -ne 0) { throw "gradle failed: $LASTEXITCODE" }

if ($Artifact -eq 'aab') {
    $aabDir = Join-Path $androidBuild "build\outputs\bundle\$BuildType"
    $aab = Get-ChildItem -Path $aabDir -Filter '*.aab' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $aab) { throw 'AAB not produced' }
    Say ('AAB: ' + $aab.FullName + '  ' + $aab.Length + ' bytes')
    $h = Get-FileHash $aab.FullName -Algorithm SHA256
    Say ('sha256: ' + $h.Hash.ToLower())
} else {
    $apkDir = Join-Path $androidBuild "build\outputs\apk\$BuildType"
    foreach ($abi in $Abis) {
        $apk = Get-ChildItem -Path $apkDir -Filter "*$abi*.apk" -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($apk) {
            Say ('APK [' + $abi + ']: ' + $apk.FullName + '  ' + $apk.Length + ' bytes')
            $h = Get-FileHash $apk.FullName -Algorithm SHA256
            Say ('sha256: ' + $h.Hash.ToLower())
        } else {
            Say "WARNING: no APK for $abi"
        }
    }
}
Say 'BUILD_OK'
