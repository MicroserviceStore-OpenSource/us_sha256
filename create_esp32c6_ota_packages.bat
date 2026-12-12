@echo off
setlocal
REM Build Esp32_C6 PIE Sha256 microservice + TestApp and wrap as ZAYA OTA packages
REM for eMR Lifecycle / Microservice Tests (ProvisioningPackage_34 keys).

if not defined EMR_PYTHON set "EMR_PYTHON=C:\Users\mail\.espressif\python_env\idf5.5_py3.11_env\Scripts\python.exe"
set "PATH=C:\Users\mail\.espressif\tools\riscv32-esp-elf\esp-16.1.0_20260609\riscv32-esp-elf\bin;D:\dev\tools\msys32\usr\bin;%PATH%"

set "EMR_ROOT=D:\dev\ZAYA\Ports\ESP32\esp-idf\examples\wifi\getting_started\eMR"
set "TOOL=%EMR_ROOT%\Tools\ZEntityPackageCreator.py"
set "OUT=Output\Esp32_C6\GCC"
set "IMG=%OUT%\Image"

REM Product-34 keys (ESP32-C6 EVK / ProvisioningPackage_34).
set "PRIV=730CF31798CD6344221587833A2BB68AE7ACC1114E1E9DBA5BF1BA1E51085225"
set "PUB=809B8A9B430F7C2070DE8AF0BFE154659DA4C4C80149428029D218EFDA319B2AAECBEEB094D4DFCB9C9FDD1AA1B198EA9F2425A01D5C6F1C9435E29E4EF4EF75"
set "ENC=F4EE2B7C9428426FF7D5F5163A6BF67EDECAA5C33598B32585013141823E00DC"

REM "SHA256" and "TestApp" as 16-byte entity UIDs (hex).
set "UID_MS=53484132353600000000000000000000"
set "UID_TA=54657374417070000000000000000000"

pushd "%~dp0"

echo === Build CONFIG=esp32c6 (microservice + userlib + test app) ===
D:\dev\tools\msys32\usr\bin\make.exe CONFIG=esp32c6 all
if errorlevel 1 goto :error
D:\dev\tools\msys32\usr\bin\make.exe CONFIG=esp32c6 SHA256_VendorImage.elf
if errorlevel 1 goto :error

if not exist "%IMG%\SHA256.bin" goto :error
if not exist "%IMG%\SHA256_VendorImage.bin" goto :error

REM Capacities: power-of-two slot sizes (CPU_MEM_RANGES_NEEDS_EXP_ROUNDING=1).
REM MicroserviceAttributes.json uses CodeCapacity/RAMCapacity; keep in sync if sizes grow.
set "MS_CODE=0x1000"
set "MS_RAM=0x1000"
set "TA_CODE=0x1000"
set "TA_RAM=0x1000"

echo === OTA package: Microservice SHA256 (index 1) ===
%EMR_PYTHON% "%TOOL%" ^
    %IMG%/SHA256.bin ^
    Microservice ^
    0xFFFFFFFE %MS_CODE% 0 %MS_RAM% ^
    1 1 1 0x5A415941 0 ^
    %PRIV% %PUB% %ENC% ^
    1 XIPNotEncrypted ^
    0 0 0 %UID_MS%
if errorlevel 1 goto :error
copy /Y ZAYAUpgradePackage.bin "%OUT%\ZAYAUpgradePackage_SHA256.bin"
if errorlevel 1 goto :error

echo === OTA package: TestApp (index 2) ===
%EMR_PYTHON% "%TOOL%" ^
    %IMG%/SHA256_VendorImage.bin ^
    User ^
    0xFFFFFFFE %TA_CODE% 0 %TA_RAM% ^
    1 1 2 0x5A415941 0 ^
    %PRIV% %PUB% %ENC% ^
    1 XIPNotEncrypted ^
    0 0 0 %UID_TA%
if errorlevel 1 goto :error
copy /Y ZAYAUpgradePackage.bin "%OUT%\ZAYAUpgradePackage_TestApp.bin"
if errorlevel 1 goto :error

echo.
echo Packages:
echo   %OUT%\ZAYAUpgradePackage_SHA256.bin
echo   %OUT%\ZAYAUpgradePackage_TestApp.bin
popd
exit /b 0

:error
set "EXIT_CODE=%errorlevel%"
echo CREATE_PACKAGE_FAIL %EXIT_CODE%
popd
exit /b %EXIT_CODE%
