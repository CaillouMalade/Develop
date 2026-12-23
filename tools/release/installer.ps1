# SPDX-License-Identifier: GPL-3.0-or-later
$ErrorActionPreference = 'Stop'
$work = Join-Path $env:RUNNER_TEMP 'release-build'
$app = Join-Path $work 'verified/Final/Develop'
$dest = Join-Path $work 'assets'
$install = Join-Path $work 'Installed app/Develop'
$version = $env:RELEASE_TAG.Substring(1)
$compiler = Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6/ISCC.exe'
$lock = Get-Content -Raw -LiteralPath "$work/evidence/lock.json" | ConvertFrom-Json
if ((Get-FileHash -LiteralPath $compiler).Hash -ne $lock.components.'inno-setup'.compilerSha256) {
    throw 'unreviewed Inno Setup compiler'
}
& $compiler "/DVersion=$version" "/DPayload=$app" "/DDest=$dest" packaging/windows/develop.iss
if ($LASTEXITCODE) { throw 'Inno Setup failed' }
$exe = Join-Path $dest "Develop-$version-windows-x64-setup.exe"
$process = Start-Process -FilePath $exe -ArgumentList "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /DIR=""$install""" -Wait -PassThru -WindowStyle Hidden
if ($process.ExitCode) { throw 'installer smoke test failed' }
function Get-PayloadHashes($folder) {
    Get-ChildItem -LiteralPath $folder -Recurse -File | ForEach-Object {
        $_.FullName.Substring($folder.Length) + ' ' + (Get-FileHash -LiteralPath $_.FullName).Hash
    }
}
if (Compare-Object (Get-PayloadHashes $app) (Get-PayloadHashes $install)) {
    throw 'installed payload differs from portable app'
}
python -B src/tests/develop_smoke.py "$install/bin/darktable-cli.exe" "$work/Installer test"
if ($LASTEXITCODE) { throw 'installed app failed' }
