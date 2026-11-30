# Builds the app and zips it with ffmpeg.exe, to share: the other PC only needs 64-bit
# Windows 10 or 11.
#
#   .\build-portable.ps1                              writes dist\ClipFitter.zip
#   .\build-portable.ps1 -FfmpegFolder D:\ffmpeg      takes ffmpeg from another folder
#   .\build-portable.ps1 -OutputFolder D:\share       writes the zip somewhere else
#
# Needs what build.bat needs, and an ffmpeg build with libx264 (bin\ffmpeg.exe and LICENSE).
# ffmpeg builds with libx264 are GPL software: the zip includes its licence; also say where the
# source is when sharing.

param(
    [string]$FfmpegFolder = "C:\ffmpeg",
    [string]$OutputFolder = (Join-Path $PSScriptRoot "dist")
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"    # the progress bar makes zipping much slower

foreach ($file in "bin\ffmpeg.exe", "LICENSE") {
    if (-not (Test-Path (Join-Path $FfmpegFolder $file))) {
        throw "$file was not found in $FfmpegFolder. Point -FfmpegFolder at an ffmpeg build."
    }
}

& (Join-Path $PSScriptRoot "build.bat")
if ($LASTEXITCODE -ne 0) {
    throw "The build failed."
}

# Gather the files in a folder of their own, so that unzipping makes one "ClipFitter" folder.
$staging = Join-Path ([IO.Path]::GetTempPath()) ("ClipFitter-portable-" + [guid]::NewGuid())
$folder = Join-Path $staging "ClipFitter"
New-Item -ItemType Directory -Force $folder, $OutputFolder | Out-Null
$app = Join-Path $PSScriptRoot "app"
Copy-Item (Join-Path $app "ClipFitter.exe"), (Join-Path $app "ffmpeg-libraries-LICENSE.txt") $folder
Copy-Item (Join-Path $app "*.dll") $folder
Copy-Item (Join-Path $FfmpegFolder "bin\ffmpeg.exe") $folder
Copy-Item (Join-Path $FfmpegFolder "LICENSE") (Join-Path $folder "ffmpeg-LICENSE.txt")

Write-Output "Zipping ..."
$zip = Join-Path $OutputFolder "ClipFitter.zip"
Compress-Archive -Path $folder -DestinationPath $zip -Force
Remove-Item $staging -Recurse -Force

Write-Output ("{0}  ({1:N0} MB)" -f $zip, ((Get-Item $zip).Length / 1e6))
