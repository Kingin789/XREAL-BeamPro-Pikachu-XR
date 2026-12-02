param(
    [switch]$Install
)

$ErrorActionPreference = 'Stop'
$projRoot = Split-Path -Parent $MyInvocation.MyCommand.Path
$mainDir  = Join-Path $projRoot 'android\app\src\main'
$distDir  = Join-Path $projRoot 'dist'
$stageDir = Join-Path $env:TEMP 'pikachuxr_build'

$javaHome   = 'C:\Program Files\Android\Android Studio\jbr'
$sdkRoot    = "$env:LOCALAPPDATA\Android\Sdk"
$buildTools = "$sdkRoot\build-tools\36.0.0"
$androidJar = "$sdkRoot\platforms\android-36\android.jar"
$ndkClang   = "$sdkRoot\ndk\28.2.13676358\toolchains\llvm\prebuilt\windows-x86_64\bin\aarch64-linux-android28-clang++.cmd"

$java      = "$javaHome\bin\java.exe"
$javac     = "$javaHome\bin\javac.exe"
$keytool   = "$javaHome\bin\keytool.exe"
$aapt2     = "$buildTools\aapt2.exe"
$d8jar     = "$buildTools\lib\d8.jar"
$zipalign  = "$buildTools\zipalign.exe"
$apksigner = "$buildTools\apksigner.bat"
$adb       = "$sdkRoot\platform-tools\adb.exe"

Write-Host "=== [0/6] Auto-Rigging & Exporting Skinned PKMR Models + Mastering 19 Pikachu Voices ===" -ForegroundColor Cyan
New-Item -ItemType Directory -Force -Path $distDir | Out-Null
& python (Join-Path $projRoot 'tools\auto_rig_and_export.py')
if ($LASTEXITCODE -ne 0) { throw "auto_rig_and_export.py failed!" }
$voiceScript = Join-Path $projRoot 'tools\master_pikachu_voices.py'
if (Test-Path -LiteralPath $voiceScript) {
    & python $voiceScript
    if ($LASTEXITCODE -ne 0) { throw "master_pikachu_voices.py failed!" }
}
$btlScript = Join-Path $projRoot 'tools\export_3ds_battle_pkmr.py'
$btlCheck  = Join-Path $mainDir 'assets\models\btl_mewtwo.pkmr'
if ((Test-Path -LiteralPath $btlScript) -and -not (Test-Path -LiteralPath $btlCheck)) {
    & python $btlScript
    if ($LASTEXITCODE -ne 0) { throw "export_3ds_battle_pkmr.py failed!" }
}

if (Test-Path -LiteralPath $stageDir) {
    Remove-Item -LiteralPath $stageDir -Recurse -Force
}
$stageMain = Join-Path $stageDir 'main'
$buildDir  = Join-Path $stageDir 'out'
New-Item -ItemType Directory -Force -Path $stageMain, "$buildDir\res_flat", "$buildDir\gen", "$buildDir\classes", "$buildDir\dex" | Out-Null

Copy-Item -Path (Join-Path $mainDir '*') -Destination $stageMain -Recurse -Force
$feelCfg = Join-Path $projRoot 'pika_feel_config.ini'
if (Test-Path -LiteralPath $feelCfg) {
    New-Item -ItemType Directory -Force -Path "$stageMain\assets" | Out-Null
    Copy-Item -LiteralPath $feelCfg -Destination "$stageMain\assets\pika_feel_config.ini" -Force
}
Copy-Item -LiteralPath (Join-Path $projRoot 'android\app\nrsdk_runtime.dex') -Destination (Join-Path $stageDir 'nrsdk_runtime.dex') -Force

Write-Host "=== [1/6] Compiling Native C++17 48-Bone Skinned Pikachu + NRSDK Bare-Hand Engine (libpikachu_mr.so, 16KB Page Aligned) ===" -ForegroundColor Cyan
$cppSrc = "$stageMain\cpp\pikachu_mr.cpp"
$outSo  = "$stageMain\jniLibs\arm64-v8a\libpikachu_mr.so"
$llvmNm = "$sdkRoot\ndk\28.2.13676358\toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-nm.exe"
& $ndkClang -std=c++17 -O3 -fPIC -shared "-Wl,-z,max-page-size=16384" -Wall -Wextra -Wno-unused-parameter $cppSrc -o $outSo -lGLESv3 -ljnigraphics -landroid -llog -ldl -lm
if ($LASTEXITCODE -ne 0) { throw "Native C++ compilation failed!" }

$pyJniCheck = "$buildDir\verify_jni_symbols.py"
$pyJniCode = @'
import re, struct, subprocess, sys

java_file, so_file, nm_bin = sys.argv[1], sys.argv[2], sys.argv[3]
src = open(java_file, 'r', encoding='utf-8').read()
decl = re.findall(r'public\s+static\s+native\s+\S+\s+(\w+)\s*\(', src)
nm_out = subprocess.check_output([nm_bin, '-D', '--defined-only', so_file], text=True)
exported = set()
for line in nm_out.splitlines():
    parts = line.strip().split()
    if parts:
        exported.add(parts[-1])

missing = []
for m in decl:
    sym = f'Java_com_xreal_pikachuxr_PikaNative_{m}'
    if sym not in exported:
        missing.append(sym)

if missing:
    print(f'[FATAL] Missing {len(missing)} JNI symbols in libpikachu_mr.so:', missing)
    sys.exit(1)

with open(so_file, 'rb') as f:
    ehdr = f.read(64)
    e_phoff = struct.unpack_from('<Q', ehdr, 32)[0]
    e_phentsize, e_phnum = struct.unpack_from('<HH', ehdr, 54)
    f.seek(e_phoff)
    min_align = None
    for _ in range(e_phnum):
        ph = f.read(e_phentsize)
        p_type = struct.unpack_from('<I', ph, 0)[0]
        p_align = struct.unpack_from('<Q', ph, 48)[0]
        if p_type == 1:
            min_align = p_align if min_align is None else min(min_align, p_align)

print(f'[JNI & 16KB OK] {len(decl)}/{len(decl)} PikaNative JNI symbols matched 1:1 | ELF PT_LOAD p_align=0x{min_align:x}')
if min_align is not None and min_align < 16384:
    print(f'[FATAL] libpikachu_mr.so PT_LOAD alignment {min_align} < 16384!')
    sys.exit(1)
'@
[System.IO.File]::WriteAllText($pyJniCheck, $pyJniCode, (New-Object System.Text.UTF8Encoding($false)))
& python $pyJniCheck "$stageMain\java\com\xreal\pikachuxr\PikaNative.java" $outSo $llvmNm
if ($LASTEXITCODE -ne 0) { throw "JNI symbol or 16KB ELF alignment check failed!" }

Copy-Item -LiteralPath $outSo -Destination (Join-Path $mainDir 'jniLibs\arm64-v8a\libpikachu_mr.so') -Force

Write-Host "=== [2/6] Compiling & Linking Android Resources (com.xreal.pikachuxr v1.0) ===" -ForegroundColor Cyan
$flatZip = "$buildDir\res_flat\compiled_res.zip"
& $aapt2 compile --dir "$stageMain\res" -o $flatZip
if ($LASTEXITCODE -ne 0) { throw "aapt2 compile failed!" }

$unsignedApk = "$buildDir\unsigned.apk"
& $aapt2 link -o $unsignedApk `
    -I $androidJar `
    --manifest "$stageMain\AndroidManifest.xml" `
    --java "$buildDir\gen" `
    --min-sdk-version 28 `
    --target-sdk-version 33 `
    --version-code 1 `
    --version-name "1.0-PikaHandMR" `
    --auto-add-overlay `
    -0 .so -0 .dat -0 .pkmr -0 .png `
    $flatZip
if ($LASTEXITCODE -ne 0) { throw "aapt2 link failed!" }

Write-Host "=== [3/6] Compiling Java Sources (JDK 17) ===" -ForegroundColor Cyan
$javaFiles = @()
$javaFiles += (Get-ChildItem "$stageMain\java" -Recurse -Filter '*.java').FullName
$javaFiles += (Get-ChildItem "$buildDir\gen" -Recurse -Filter '*.java').FullName
$javacArgs = "$buildDir\javac_sources.txt"
[System.IO.File]::WriteAllLines($javacArgs, $javaFiles, (New-Object System.Text.UTF8Encoding($false)))

& $javac -encoding UTF-8 --release 17 -classpath $androidJar -d "$buildDir\classes" "@$javacArgs"
if ($LASTEXITCODE -ne 0) { throw "javac compilation failed!" }

Write-Host "=== [4/6] Merging DEX (com.xreal.pikachuxr + pure nrsdk_runtime.dex) ===" -ForegroundColor Cyan
$classFiles = (Get-ChildItem "$buildDir\classes" -Recurse -Filter '*.class').FullName
$d8Inputs = @() + $classFiles + @("$stageDir\nrsdk_runtime.dex")
$d8ArgFile = "$buildDir\d8_inputs.txt"
[System.IO.File]::WriteAllLines($d8ArgFile, $d8Inputs, (New-Object System.Text.UTF8Encoding($false)))

& $java -cp $d8jar com.android.tools.r8.D8 --min-api 28 --lib $androidJar --output "$buildDir\dex" "@$d8ArgFile"
if ($LASTEXITCODE -ne 0) { throw "D8 DEX merge failed!" }

Write-Host "=== [5/6] Packaging Assets, Native arm64 Libraries & 16KB Zipaligning ===" -ForegroundColor Cyan
$pyPack = "$buildDir\pack_apk.py"
$pyCode = @"
import os, sys, zipfile

apk_path, dex_dir, assets_root, jni_dir = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
store_exts = {'.gz', '.webp', '.png', '.jpg', '.jpeg', '.mp3', '.wav', '.ogg', '.glb', '.pkmr', '.so', '.dat'}

with zipfile.ZipFile(apk_path, 'a') as zf:
    for fn in sorted(os.listdir(dex_dir)):
        if fn.endswith('.dex'):
            zf.write(os.path.join(dex_dir, fn), fn, compress_type=zipfile.ZIP_DEFLATED, compresslevel=1)
    for root, _, files in os.walk(assets_root):
        for fn in files:
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, assets_root).replace('\\', '/')
            ext = os.path.splitext(fn)[1].lower()
            ctype = zipfile.ZIP_STORED if ext in store_exts else zipfile.ZIP_DEFLATED
            zf.write(full, 'assets/' + rel, compress_type=ctype, compresslevel=None if ctype == zipfile.ZIP_STORED else 1)
    for fn in sorted(os.listdir(jni_dir)):
        if fn.endswith('.so'):
            zf.write(os.path.join(jni_dir, fn), 'lib/arm64-v8a/' + fn, compress_type=zipfile.ZIP_STORED)
"@
[System.IO.File]::WriteAllText($pyPack, $pyCode, (New-Object System.Text.UTF8Encoding($false)))
& python $pyPack $unsignedApk "$buildDir\dex" "$stageMain\assets" "$stageMain\jniLibs\arm64-v8a"
if ($LASTEXITCODE -ne 0) { throw "Python ZIP packaging failed!" }

$alignedApk = "$buildDir\aligned.apk"
& $zipalign -P 16 -f 4 $unsignedApk $alignedApk
if ($LASTEXITCODE -ne 0) { throw "zipalign failed!" }

Write-Host "=== [6/6] Signing APK (v1 + v2 + v3) ===" -ForegroundColor Cyan
$keystore = "$env:USERPROFILE\.android\debug.keystore"
if (-not (Test-Path -LiteralPath $keystore)) {
    New-Item -ItemType Directory -Force -Path (Split-Path $keystore) | Out-Null
    & $keytool -genkeypair -v -keystore $keystore -storepass android -alias androiddebugkey -keypass android -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US"
}

$signedStageApk = "$buildDir\XREAL-PikachuPartner-XR-v1.0.apk"
& $apksigner sign --ks $keystore --ks-key-alias androiddebugkey --ks-pass pass:android --key-pass pass:android --min-sdk-version 26 --v1-signing-enabled true --v2-signing-enabled true --v3-signing-enabled true --out $signedStageApk $alignedApk
if ($LASTEXITCODE -ne 0) { throw "apksigner failed!" }

& $zipalign -c -P 16 4 $signedStageApk
if ($LASTEXITCODE -ne 0) { throw "16KB zipalign verification failed on signed APK!" }
& $apksigner verify --verbose $signedStageApk | Out-Null
if ($LASTEXITCODE -ne 0) { throw "apksigner verification failed!" }

$distApk   = Join-Path $distDir 'XREAL-PikachuPartner-XR-v1.0.apk'
$cnName    = [regex]::Unescape('\u76ae\u5361\u4e18AR\u7a7a\u95f4\u4f19\u4f34XR-24\u52a8\u4f5c\u6d4b\u8bd5\u7248.apk')
$compatName= [regex]::Unescape('\u76ae\u5361\u4e18AR\u7a7a\u95f4\u4f19\u4f34XR-\u5168\u8bbe\u5907\u5168\u773c\u955c\u517c\u5bb9\u7248.apk')
$rootApk   = Join-Path $projRoot $cnName
$compatApk = Join-Path $projRoot $compatName

Copy-Item -LiteralPath $signedStageApk -Destination $distApk -Force
Copy-Item -LiteralPath $signedStageApk -Destination $rootApk -Force
Copy-Item -LiteralPath $signedStageApk -Destination $compatApk -Force
$ghDir = Join-Path $projRoot ([regex]::Unescape('GitHub\u53d1\u5e03\u5305'))
if (Test-Path -LiteralPath $ghDir) {
    Copy-Item -LiteralPath $signedStageApk -Destination (Join-Path $ghDir 'XREAL-PikachuPartner-XR.apk') -Force
}

$sizeMB = [math]::Round((Get-Item -LiteralPath $distApk).Length / 1MB, 2)
Write-Host "[SUCCESS] Built & Verified 16KB-Aligned Signed APK ($sizeMB MB):" -ForegroundColor Green
Write-Host "  -> $compatApk" -ForegroundColor Green
Write-Host "  -> $rootApk" -ForegroundColor Green
Write-Host "  -> $distApk" -ForegroundColor Green

if ($Install) {
    Write-Host "=== Installing com.xreal.pikachuxr to connected phone via ADB ===" -ForegroundColor Cyan
    & $adb install -r $signedStageApk
    & $adb shell pm grant com.xreal.pikachuxr android.permission.CAMERA 2>$null
    & $adb shell pm grant com.xreal.pikachuxr android.permission.RECORD_AUDIO 2>$null
}
